/*
 * Copyright (c) 2026 Oleksii Mamontov <mamontov1@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 *
 * LIN engine: CANgaroo lin_usb protocol <-> Zephyr LIN API.
 *
 * Master  (LIN_USB_FLAG_MASTER):      LIN_MODE_COMMANDER, the active schedule table is
 *                                     run by a k_timer: publisher slots -> lin_send(),
 *                                     subscriber slots -> lin_receive(), disabled slots
 *                                     send nothing (empty slot, only its time passes).
 * Slave   (no flags):                 LIN_MODE_RESPONDER. Table 0 holds this node's frames:
 *                                     publisher entries are answered with lin_response(),
 *                                     subscriber entries are read with lin_read(), disabled
 *                                     entries are ignored. Any other header is read with
 *                                     unknown length and reported, or ignored with
 *                                     LIN_USB_FLAG_IGNORE_UNKNOWN_FRAMES (strict node: a LIN
 *                                     slave task publishes, subscribes or ignores a frame).
 * Monitor (LIN_USB_FLAG_LISTEN_ONLY): LIN_MODE_RESPONDER, never transmits; every header is
 *                                     read with unknown length.
 *
 * Entry directions (lin_usb_protocol_ext.h): publisher, subscriber, disabled, subscriber
 * with automatic length (response of unknown length, as in the monitor).
 *
 * Unknown length: lin_read() with LIN_MAX_DLEN data bytes. A shorter response ends at the next
 * break or at the timeout and comes back as LIN_EVT_RX_DATA with -EAGAIN, the bytes received
 * so far and the last byte as checksum; the checksum is checked here (enhanced, then classic).
 * A full 8 byte response is checked by the driver with the checksum type of the LIN version.
 *
 * The 1 kOhm commander pull-up (lin-commander-gpios in zephyr,user) is on in master mode.
 *
 * Every frame on the bus is reported to the host with lin_usb_report_frame(). The timestamp
 * of a frame is the time of its header (break), not the time of the report: a short response
 * of unknown length is reported only at the next break or at the timeout.
 * LIN callbacks run in ISR context; nothing here blocks.
 */

#include <string.h>

#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/led.h>
#include <zephyr/drivers/lin.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>

#include <lin_usb/lin_usb.h>

#include "cannectivity.h"

LOG_MODULE_REGISTER(lin_engine, CONFIG_CANNECTIVITY_LOG_LEVEL);

#define LIN_USB_NODE DT_NODELABEL(lin_usb0)

#define LIN_TABLES  CONFIG_USBD_LIN_USB_SCHEDULE_TABLES
#define LIN_ENTRIES CONFIG_USBD_LIN_USB_SCHEDULE_ENTRIES

/* Slot length when the host gives none */
#define LIN_DEFAULT_SLOT_MS 10U

/* Diagnostic frames always use the classic checksum */
#define LIN_ID_MASTER_REQ 0x3CU
#define LIN_ID_SLAVE_RESP 0x3DU

enum lin_role {
	LIN_ROLE_SLAVE,
	LIN_ROLE_MASTER,
	LIN_ROLE_MONITOR,
};

struct lin_slot {
	lin_usb_schedule_entry_t e;
	bool valid;
};

struct lin_channel {
	const struct device *lin;
	uint8_t ch;

	lin_usb_bus_config_t cfg;
	enum lin_role role;
	bool running;
	bool paused;
	bool sleeping;
	bool error;

	struct lin_slot tables[LIN_TABLES][LIN_ENTRIES];
	uint8_t table;
	uint8_t entry_count;
	uint8_t slot;

	/* Requested schedule table, taken over at the start of the next slot (LIN 2.2A 2.4.3) */
	bool table_pending;
	uint8_t next_table;
	uint8_t next_entry_count;
	bool sleep_pending; /* go-to-sleep command requested, sent when the bus is free */
	bool sleep_sent;    /* go-to-sleep command is the frame in flight */

	struct k_timer timer;

	/* Frame in flight (master: current slot, responder: current header) */
	struct lin_msg msg;
	uint8_t pid;
	bool tx;          /* this node sends the response */
	bool auto_len;    /* response of unknown length (monitor) */
	bool ignored;     /* frame of other nodes: received, but not reported */
	bool in_frame;    /* the driver works on msg, its end is reported by an event */
	bool in_response; /* the header is done, the response is running */
	uint32_t header_milliseconds; /* k_uptime of the header of the frame in flight */
};

#define LIN_CH_INIT(node_id, prop, idx)                                                            \
	{                                                                                          \
		.lin = DEVICE_DT_GET(DT_PHANDLE_BY_IDX(node_id, prop, idx)),                       \
		.ch = idx,                                                                         \
	},

static struct lin_channel lin_channels[] = {
	DT_FOREACH_PROP_ELEM(LIN_USB_NODE, lin_controllers, LIN_CH_INIT)
};

static const struct device *const lin_usb_dev = DEVICE_DT_GET(LIN_USB_NODE);

/* LIN commander pull-up (optional), one controller */
#define LIN_USER_NODE DT_PATH(zephyr_user)

#if DT_NODE_HAS_PROP(LIN_USER_NODE, lin_commander_gpios)
static const struct gpio_dt_spec lin_commander_gpio =
	GPIO_DT_SPEC_GET(LIN_USER_NODE, lin_commander_gpios);

static int lin_commander_pullup_init(void)
{
	if (!gpio_is_ready_dt(&lin_commander_gpio)) {
		LOG_ERR("LIN commander pull-up GPIO not ready");
		return -ENODEV;
	}

	return gpio_pin_configure_dt(&lin_commander_gpio, GPIO_OUTPUT_INACTIVE);
}

static void lin_commander_pullup_set(bool on)
{
	(void)gpio_pin_set_dt(&lin_commander_gpio, on ? 1 : 0);
}
#else
static inline int lin_commander_pullup_init(void)
{
	return 0;
}

static inline void lin_commander_pullup_set(bool on)
{
	ARG_UNUSED(on);
}
#endif /* lin-commander-gpios */

/* ------------------------------------------------------------------------- */

/* Header (34 bit) + response, LIN TFrame_Max = 1.4 * nominal, plus 2 ms */
static uint32_t lin_frame_timeout_ms(const struct lin_channel *c, uint8_t dlc)
{
	uint32_t baud = sys_le32_to_cpu(c->cfg.baudrate);
	uint32_t bits = 34U + 10U * ((dlc != 0U ? dlc : LIN_MAX_DLEN) + 1U);

	if (baud == 0U) {
		baud = 19200U;
	}

	return (bits * 1400U) / baud + 2U;
}

static k_timeout_t lin_frame_timeout(const struct lin_channel *c, uint8_t dlc)
{
	return K_MSEC(lin_frame_timeout_ms(c, dlc));
}

/*
 * Master lin_receive(): a missing or short response ends at this timeout, before the next
 * slot (LIN: accept the frame up to the next frame slot).
 */
static k_timeout_t lin_slot_timeout(const struct lin_channel *c, uint8_t dlc, uint16_t period_ms)
{
	uint32_t timeout_ms = lin_frame_timeout_ms(c, dlc);
	uint32_t slot_ms = (period_ms != 0U) ? period_ms : LIN_DEFAULT_SLOT_MS;

	if (slot_ms > 1U && timeout_ms > slot_ms - 1U) {
		timeout_ms = slot_ms - 1U;
	}

	return K_MSEC(timeout_ms);
}

static enum lin_checksum_type lin_cs_type(const struct lin_channel *c, uint8_t id)
{
	if (id == LIN_ID_MASTER_REQ || id == LIN_ID_SLAVE_RESP ||
	    c->cfg.lin_version == LIN_USB_VERSION_1_3) {
		return LIN_CHECKSUM_CLASSIC;
	}

	return LIN_CHECKSUM_ENHANCED;
}

static uint8_t lin_checksum(uint8_t pid, const uint8_t *data, uint8_t len, bool enhanced)
{
	uint16_t sum = enhanced ? pid : 0U;

	for (uint8_t i = 0; i < len; i++) {
		sum += data[i];
		if (sum > 0xFFU) {
			sum -= 0xFFU;
		}
	}

	return (uint8_t)~sum;
}

/* ------------------------------------------------------------------------- */
/* LIN activity LEDs (optional, in the board DTS or overlay):                 */
/*   led_lin_rx + led_lin_tx : separate RX and TX LEDs                        */
/*   led_lin                 : one LED for both directions                    */

#define LIN_LED_ON_MS   30U
#define LIN_LED_BOOT_MS 600U

#if DT_NODE_EXISTS(DT_NODELABEL(led_lin_rx)) && DT_NODE_EXISTS(DT_NODELABEL(led_lin_tx))
#define LIN_HAS_LEDS 1

enum {
	LIN_LED_RX,
	LIN_LED_TX,
};

static const struct led_dt_spec lin_leds[] = {
	[LIN_LED_RX] = LED_DT_SPEC_GET(DT_NODELABEL(led_lin_rx)),
	[LIN_LED_TX] = LED_DT_SPEC_GET(DT_NODELABEL(led_lin_tx)),
};
#elif DT_NODE_EXISTS(DT_NODELABEL(led_lin))
#define LIN_HAS_LEDS 1

/* One LED: RX and TX flash the same LED */
enum {
	LIN_LED_RX = 0,
	LIN_LED_TX = 0,
};

static const struct led_dt_spec lin_leds[] = {
	LED_DT_SPEC_GET(DT_NODELABEL(led_lin)),
};
#else
#define LIN_HAS_LEDS 0
#endif

#if LIN_HAS_LEDS
static struct k_timer lin_led_timers[ARRAY_SIZE(lin_leds)];

static void lin_led_off(struct k_timer *timer)
{
	(void)led_off_dt(k_timer_user_data_get(timer));
}

/* Flash the RX or TX LED for one frame (ISR safe) */
static void lin_led_activity(bool tx)
{
	unsigned int i = tx ? LIN_LED_TX : LIN_LED_RX;

	if (k_timer_remaining_get(&lin_led_timers[i]) == 0U) {
		(void)led_on_dt(&lin_leds[i]);
		k_timer_start(&lin_led_timers[i], K_MSEC(LIN_LED_ON_MS), K_NO_WAIT);
	}
}

static int lin_leds_init(void)
{
	for (size_t i = 0; i < ARRAY_SIZE(lin_leds); i++) {
		if (!led_is_ready_dt(&lin_leds[i])) {
			LOG_ERR("LIN LED %u not ready", (unsigned int)i);
			return -ENODEV;
		}

		k_timer_init(&lin_led_timers[i], lin_led_off, NULL);
		k_timer_user_data_set(&lin_led_timers[i], (void *)&lin_leds[i]);

		/* LIN LEDs on at power-up, together with the CAN boot animation */
		(void)led_on_dt(&lin_leds[i]);
		k_timer_start(&lin_led_timers[i], K_MSEC(LIN_LED_BOOT_MS), K_NO_WAIT);
	}

	return 0;
}
#else
static inline void lin_led_activity(bool tx)
{
	ARG_UNUSED(tx);
}
#endif /* LIN LEDs */

/* Remember when the header of the frame in flight started (its report carries this time) */
static void lin_header_started(struct lin_channel *c)
{
	uint32_t now = k_uptime_get_32();

	/* 0 asks lin_usb_report_frame() for the report time: avoid it */
	c->header_milliseconds = now != 0U ? now : 1U;
}

static void lin_report(struct lin_channel *c, uint8_t pid, const uint8_t *data, uint8_t dlc,
		       uint8_t flags)
{
	lin_usb_host_frame_t f = {
		.lin_id = pid,
		.channel = c->ch,
		.dlc = dlc,
		.flags = flags,
		/* A frame: time of its header. Wakeup (no frame): 0 = time of the report */
		.timestamp_ms = (flags & LIN_USB_FRAME_FLAG_WAKEUP) != 0U
					? 0U
					: sys_cpu_to_le32(c->header_milliseconds),
	};

	if (data != NULL && dlc > 0U) {
		memcpy(f.data, data, MIN(dlc, sizeof(f.data)));
	}

	c->error = (flags & LIN_USB_FRAME_FLAG_ERROR) != 0U;
	lin_led_activity((flags & LIN_USB_FRAME_FLAG_SUBSCRIBER) == 0U);
	(void)lin_usb_report_frame(lin_usb_dev, &f);
}

static struct lin_slot *lin_find(struct lin_channel *c, uint8_t table, uint8_t id)
{
	for (uint8_t i = 0; i < LIN_ENTRIES; i++) {
		struct lin_slot *s = &c->tables[table][i];

		if (s->valid && s->e.lin_id == id) {
			return s;
		}
	}

	return NULL;
}

/* ------------------------------------------------------------------------- */
/* Master schedule                                                           */

static void lin_schedule_next(struct lin_channel *c, uint16_t period_ms)
{
	k_timer_start(&c->timer, K_MSEC(period_ms != 0U ? period_ms : LIN_DEFAULT_SLOT_MS),
		      K_NO_WAIT);
}

/* Start of a slot: take over the requested schedule table */
static void lin_apply_pending_table(struct lin_channel *c)
{
	if (c->table_pending) {
		c->table_pending = false;
		c->table = c->next_table;
		c->entry_count = c->next_entry_count;
		c->slot = 0;
	}
}

/*
 * End of the go-to-sleep command. The bus sleeps only if the command was transmitted
 * (LIN 2.2A 7.2.5.2), otherwise the schedule goes on.
 */
static void lin_go_to_sleep_finished(struct lin_channel *c, bool transmitted)
{
	c->sleep_sent = false;
	if (transmitted) {
		c->sleeping = true;
	} else {
		lin_schedule_next(c, 0U);
	}
}

/* Go-to-sleep command 0x3C 00 FF.. (LIN 2.2A 2.6.3). A running frame is not interrupted */
static void lin_send_go_to_sleep(struct lin_channel *c)
{
	int err;

	if (c->in_frame) {
		lin_schedule_next(c, 1U);
		return;
	}

	memset(&c->msg, 0, sizeof(c->msg));
	memset(c->msg.data, 0xFF, sizeof(c->msg.data));
	c->msg.id = LIN_ID_MASTER_REQ;
	c->msg.data_len = 8U;
	c->msg.data[0] = 0x00U;
	c->msg.checksum_type = LIN_CHECKSUM_CLASSIC;
	c->pid = lin_compute_pid(LIN_ID_MASTER_REQ);
	c->tx = true;
	c->auto_len = false;
	c->in_response = false;
	c->in_frame = true;
	c->sleep_sent = true;
	lin_header_started(c);

	err = lin_send(c->lin, &c->msg, lin_frame_timeout(c, 8U));
	if (err == -EBUSY) {
		c->in_frame = false;
		c->sleep_sent = false;
		lin_schedule_next(c, 1U);
		return;
	}

	c->sleep_pending = false;
	if (err != 0) {
		LOG_ERR("ch %u: go-to-sleep not sent (err %d)", c->ch, err);
		c->in_frame = false;
		lin_go_to_sleep_finished(c, false);
	}
}

static void lin_timer_expiry(struct k_timer *timer)
{
	struct lin_channel *c = CONTAINER_OF(timer, struct lin_channel, timer);
	struct lin_slot *s;
	int err;

	if (!c->running || c->role != LIN_ROLE_MASTER) {
		return;
	}

	if (c->sleep_pending) {
		lin_send_go_to_sleep(c);
		return;
	}

	if (c->paused || c->sleeping) {
		return;
	}

	if (c->in_frame) {
		/*
		 * The previous frame still runs (table restarted, or a slot shorter than its
		 * frame): the slot starts later, no frame of the table is lost
		 */
		lin_schedule_next(c, 1U);
		return;
	}

	lin_apply_pending_table(c);
	if (c->entry_count == 0U) {
		return;
	}

	if (c->slot >= c->entry_count) {
		c->slot = 0;
	}

	s = &c->tables[c->table][c->slot++];
	lin_schedule_next(c, sys_le16_to_cpu(s->e.period_ms));

	if (!s->valid || s->e.direction == LIN_USB_DIRECTION_DISABLED) {
		/* Empty slot: no header, only the time of the slot passes */
		return;
	}

	c->in_response = false;
	c->in_frame = true;
	memset(&c->msg, 0, sizeof(c->msg));
	lin_header_started(c);
	c->msg.id = s->e.lin_id & LIN_ID_MASK;
	c->msg.data_len = s->e.dlc;
	c->msg.checksum_type = lin_cs_type(c, c->msg.id);
	c->pid = lin_compute_pid(c->msg.id);
	c->auto_len = false;

	if (s->e.direction == LIN_USB_DIRECTION_PUBLISHER) {
		c->tx = true;
		memcpy(c->msg.data, s->e.data, s->e.dlc);
		err = lin_send(c->lin, &c->msg, lin_frame_timeout(c, s->e.dlc));
	} else if (s->e.direction == LIN_USB_DIRECTION_SUBSCRIBER_AUTO_LENGTH) {
		/*
		 * Response of unknown length: read up to LIN_MAX_DLEN bytes, a shorter
		 * response ends at the timeout (-EAGAIN), its checksum type is detected
		 */
		c->tx = false;
		c->auto_len = true;
		c->msg.data_len = LIN_MAX_DLEN;
		err = lin_receive(c->lin, &c->msg,
				  lin_slot_timeout(c, LIN_MAX_DLEN,
						   sys_le16_to_cpu(s->e.period_ms)));
	} else {
		c->tx = false;
		err = lin_receive(c->lin, &c->msg,
				  lin_slot_timeout(c, s->e.dlc, sys_le16_to_cpu(s->e.period_ms)));
	}

	if (err != 0) {
		c->in_frame = false;
		LOG_DBG("ch %u: slot id 0x%02x not sent (err %d)", c->ch, c->msg.id, err);
	}
}

/* ------------------------------------------------------------------------- */
/* LIN events (ISR context)                                                  */

/*
 * Responder: is this a frame the node ignores? Either it is disabled in the response
 * table, or the node is strict and neither publishes nor subscribes the frame. The master
 * request frame is not ignored by a strict node: every slave node receives it (it carries
 * the go-to-sleep command and node configuration).
 */
static bool lin_frame_is_ignored(const struct lin_channel *c, const struct lin_slot *s, uint8_t id)
{
	if (s != NULL) {
		return s->e.direction == LIN_USB_DIRECTION_DISABLED;
	}

	return c->role == LIN_ROLE_SLAVE &&
	       (c->cfg.flags & LIN_USB_FLAG_IGNORE_UNKNOWN_FRAMES) != 0U &&
	       id != LIN_ID_MASTER_REQ;
}

static void lin_on_header(struct lin_channel *c, uint8_t pid)
{
	uint8_t id = pid & LIN_ID_MASK;
	struct lin_slot *s = NULL;
	int err;

	if (c->role == LIN_ROLE_SLAVE) {
		s = lin_find(c, 0, id);
	}

	c->ignored = lin_frame_is_ignored(c, s, id);
	lin_header_started(c);
	c->pid = pid;
	memset(&c->msg, 0, sizeof(c->msg));
	c->msg.id = id;
	c->msg.checksum_type = lin_cs_type(c, id);
	c->tx = false;
	c->auto_len = false;

	if (s != NULL && s->e.direction == LIN_USB_DIRECTION_PUBLISHER) {
		/* This node publishes the frame */
		c->tx = true;
		c->msg.data_len = s->e.dlc;
		memcpy(c->msg.data, s->e.data, s->e.dlc);
		err = lin_response(c->lin, &c->msg, lin_frame_timeout(c, s->e.dlc));
	} else if (s != NULL && s->e.direction == LIN_USB_DIRECTION_SUBSCRIBER) {
		/* Known subscriber frame */
		c->msg.data_len = s->e.dlc;
		err = lin_read(c->lin, &c->msg, lin_frame_timeout(c, s->e.dlc));
	} else {
		/*
		 * Monitor, unknown frame or subscriber with automatic length: read up to
		 * LIN_MAX_DLEN bytes, a shorter response ends at the next break or at the
		 * timeout (-EAGAIN). An ignored frame is read too, its result is dropped:
		 * a header without lin_read() leaves the driver busy until the next break,
		 * and lin_wakeup_send() fails with -EBUSY on a silent bus.
		 */
		c->auto_len = true;
		c->msg.data_len = LIN_MAX_DLEN;
		err = lin_read(c->lin, &c->msg, lin_frame_timeout(c, LIN_MAX_DLEN));
	}

	c->in_frame = (err == 0);
	c->in_response = c->in_frame;
	if (err != 0) {
		LOG_DBG("ch %u: header 0x%02x not handled (err %d)", c->ch, pid, err);
	}
}

static void lin_on_rx_data(struct lin_channel *c, const struct lin_event *evt)
{
	uint8_t n = evt->data.bytes_received;
	uint8_t id = evt->data.pid & LIN_ID_MASK;
	uint8_t flags = LIN_USB_FRAME_FLAG_SUBSCRIBER;

	if (evt->status != 0 && !(c->auto_len && n >= 1U)) {
		/*
		 * The driver takes the last byte received as the checksum. LIN 2.2A 2.5.2.2:
		 * a response that is too short is an error in the response, not a missing one
		 */
		if (n >= 1U || evt->data.checksum != 0U) {
			uint8_t data[LIN_MAX_DLEN];

			n = MIN(n, LIN_MAX_DLEN - 1U);
			memcpy(data, c->msg.data, n);
			data[n] = evt->data.checksum;
			lin_report(c, evt->data.pid, data, n + 1U,
				   flags | LIN_USB_FRAME_FLAG_RESPONDED | LIN_USB_FRAME_FLAG_ERROR);
			return;
		}

		/* No response */
		lin_report(c, evt->data.pid, NULL, c->auto_len ? 0U : c->msg.data_len,
			   flags | LIN_USB_FRAME_FLAG_ERROR);
		return;
	}

	flags |= LIN_USB_FRAME_FLAG_RESPONDED;

	if (c->auto_len && evt->status != 0) {
		/*
		 * Response shorter than LIN_MAX_DLEN, the driver did not check the
		 * checksum: try enhanced, then classic
		 */
		bool classic_only = id == LIN_ID_MASTER_REQ || id == LIN_ID_SLAVE_RESP;

		if (!classic_only &&
		    lin_checksum(evt->data.pid, c->msg.data, n, true) == evt->data.checksum) {
			flags |= LIN_USB_FRAME_FLAG_VALID | LIN_USB_FRAME_FLAG_ENHANCED_CS;
		} else if (lin_checksum(evt->data.pid, c->msg.data, n, false) ==
			   evt->data.checksum) {
			flags |= LIN_USB_FRAME_FLAG_VALID;
		} else {
			flags |= LIN_USB_FRAME_FLAG_ERROR;
		}
	} else {
		/* Driver verified the checksum */
		flags |= LIN_USB_FRAME_FLAG_VALID;
		if (c->msg.checksum_type == LIN_CHECKSUM_ENHANCED) {
			flags |= LIN_USB_FRAME_FLAG_ENHANCED_CS;
		}
	}

	/* Go to sleep: only a frame with a correct checksum is a command */
	if ((flags & LIN_USB_FRAME_FLAG_VALID) != 0U && id == LIN_ID_MASTER_REQ && n >= 1U &&
	    c->msg.data[0] == 0x00U) {
		flags |= LIN_USB_FRAME_FLAG_SLEEP;
		c->sleeping = true;
	}

	lin_report(c, evt->data.pid, c->msg.data, n, flags);
}

static void lin_event_cb(const struct device *dev, const struct lin_event *evt, void *user_data)
{
	struct lin_channel *c = user_data;
	uint8_t flags;

	ARG_UNUSED(dev);

	switch (evt->type) {
	case LIN_EVT_RX_HEADER:
		/* A header on the bus: the bus is awake */
		c->sleeping = false;
		lin_on_header(c, evt->header.pid);
		break;

	case LIN_EVT_TX_WAKEUP:
		if (evt->status == 0) {
			lin_report(c, 0, NULL, 0, LIN_USB_FRAME_FLAG_WAKEUP);
		}
		break;

	case LIN_EVT_RX_WAKEUP:
		/* Only meaningful while the bus sleeps */
		if (c->sleeping) {
			c->sleeping = false;
			/* SUBSCRIBER: received from another node (shown as RX) */
			lin_report(c, 0, NULL, 0,
				   LIN_USB_FRAME_FLAG_WAKEUP | LIN_USB_FRAME_FLAG_SUBSCRIBER);
			if (c->role == LIN_ROLE_MASTER) {
				/* First header 100..150 ms after the wakeup pulse */
				lin_schedule_next(c, 100U);
			}
		}
		break;

	case LIN_EVT_TX_HEADER:
		c->in_response = true;
		break;

	case LIN_EVT_TX_DATA:
		c->in_frame = false;
		flags = (evt->status == 0)
				? (LIN_USB_FRAME_FLAG_RESPONDED | LIN_USB_FRAME_FLAG_VALID)
				: LIN_USB_FRAME_FLAG_ERROR;
		if (c->msg.checksum_type == LIN_CHECKSUM_ENHANCED) {
			flags |= LIN_USB_FRAME_FLAG_ENHANCED_CS;
		}
		if (c->msg.id == LIN_ID_MASTER_REQ && c->msg.data[0] == 0x00U) {
			flags |= LIN_USB_FRAME_FLAG_SLEEP;
		}
		if (c->sleep_sent) {
			lin_go_to_sleep_finished(c, evt->status == 0);
		}
		lin_report(c, c->pid, c->msg.data, c->msg.data_len, flags);
		break;

	case LIN_EVT_RX_DATA:
		c->in_frame = false;
		if (!c->ignored) {
			lin_on_rx_data(c, evt);
		}
		break;

	case LIN_EVT_ERR:
		if (!c->in_frame) {
			/* Error in a header (sync or identifier): not a frame, nothing to report */
			break;
		}
		c->in_frame = false;
		if (c->ignored) {
			break;
		}
		if (evt->error_flags & LIN_ERR_INVALID_CHECKSUM) {
			/* Answered, but the checksum is wrong */
			lin_report(c, c->pid, c->msg.data, c->msg.data_len,
				   LIN_USB_FRAME_FLAG_SUBSCRIBER | LIN_USB_FRAME_FLAG_RESPONDED |
					   LIN_USB_FRAME_FLAG_ERROR);
		} else if (evt->error_flags & (LIN_ERR_BUS_COLLISION | LIN_ERR_FRAMING |
					       LIN_ERR_OVERRUN)) {
			/* Frame received by this node: report it as RX, an error in the response */
			flags = LIN_USB_FRAME_FLAG_ERROR;
			if (!c->tx) {
				flags |= LIN_USB_FRAME_FLAG_SUBSCRIBER;
				if (c->in_response) {
					flags |= LIN_USB_FRAME_FLAG_RESPONDED;
				}
			}
			if (c->sleep_sent) {
				flags |= LIN_USB_FRAME_FLAG_SLEEP;
				lin_go_to_sleep_finished(c, false);
			}
			lin_report(c, c->pid, NULL, 0, flags);
		}
		break;

	default:
		break;
	}
}

/* ------------------------------------------------------------------------- */
/* lin_usb ops (USB thread context)                                          */

static struct lin_channel *lin_get(uint8_t ch)
{
	return ch < ARRAY_SIZE(lin_channels) ? &lin_channels[ch] : NULL;
}

static void lin_channel_stop(struct lin_channel *c)
{
	c->running = false;
	c->paused = false;
	c->sleeping = false;
	c->sleep_pending = false;
	c->sleep_sent = false;
	c->table_pending = false;
	k_timer_stop(&c->timer);
	(void)lin_stop(c->lin);
	c->in_frame = false;
}

static int lin_op_configure(const struct device *dev, uint8_t ch, const lin_usb_bus_config_t *cfg,
			    void *user_data)
{
	struct lin_channel *c = lin_get(ch);

	ARG_UNUSED(dev);
	ARG_UNUSED(user_data);

	if (c == NULL) {
		return -EINVAL;
	}

	/* A new bus config drops the running schedule (CANgaroo re-uploads it) */
	lin_channel_stop(c);
	memset(c->tables, 0, sizeof(c->tables));

	c->cfg = *cfg;
	if (cfg->flags & LIN_USB_FLAG_LISTEN_ONLY) {
		c->role = LIN_ROLE_MONITOR;
	} else if (cfg->flags & LIN_USB_FLAG_MASTER) {
		c->role = LIN_ROLE_MASTER;
	} else {
		c->role = LIN_ROLE_SLAVE;
	}

	LOG_INF("ch %u: %s%s, %u baud, LIN version %u", ch,
		c->role == LIN_ROLE_MASTER ? "master" : c->role == LIN_ROLE_SLAVE ? "slave"
										   : "monitor",
		(c->role == LIN_ROLE_SLAVE &&
		 (cfg->flags & LIN_USB_FLAG_IGNORE_UNKNOWN_FRAMES) != 0U) ? " (strict node)" : "",
		sys_le32_to_cpu(cfg->baudrate), cfg->lin_version);

	return 0;
}

static int lin_op_set_mode(const struct device *dev, uint8_t ch, const lin_usb_mode_t *mode,
			   void *user_data)
{
	struct lin_channel *c = lin_get(ch);
	struct lin_config lcfg = {0};
	int err;

	ARG_UNUSED(dev);
	ARG_UNUSED(user_data);

	if (c == NULL) {
		return -EINVAL;
	}

	switch (mode->mode) {
	case LIN_USB_MODE_STOP:
		lin_channel_stop(c);
		return 0;

	case LIN_USB_MODE_PAUSE:
		c->paused = true;
		k_timer_stop(&c->timer);
		lin_apply_pending_table(c);
		return 0;

	case LIN_USB_MODE_START:
		break;

	default:
		return -EINVAL;
	}

	if (c->running && c->paused && mode->table_id == c->table) {
		/* Resume */
		c->paused = false;
		lin_schedule_next(c, 1U);
		return 0;
	}

	if (c->running) {
		unsigned int key = irq_lock();

		/* Switch schedule table without touching the bus config */
		if (c->role == LIN_ROLE_MASTER && !c->paused &&
		    k_timer_remaining_get(&c->timer) != 0U) {
			/* A slot is running: the switch waits for the start of the next one */
			c->next_table = mode->table_id;
			c->next_entry_count = mode->entry_count;
			c->table_pending = true;
			irq_unlock(key);
			return 0;
		}
		irq_unlock(key);

		k_timer_stop(&c->timer);
		c->table = mode->table_id;
		c->entry_count = mode->entry_count;
		c->slot = 0;
		c->paused = false;
		if (c->role == LIN_ROLE_MASTER) {
			lin_schedule_next(c, 1U);
		}
		return 0;
	}

	lcfg.mode = (c->role == LIN_ROLE_MASTER) ? LIN_MODE_COMMANDER : LIN_MODE_RESPONDER;
	lcfg.baudrate = sys_le32_to_cpu(c->cfg.baudrate) != 0U ? sys_le32_to_cpu(c->cfg.baudrate)
								: 19200U;
	lcfg.break_len = 13U;
	lcfg.break_delimiter_len = 1U;
	/* Compare the echo of every sent byte (TJA1021 loops TXD back to RXD) */
	lcfg.flags = LIN_BUS_CONFLICT_DETECTION;

	err = lin_configure(c->lin, &lcfg);
	if (err != 0) {
		LOG_ERR("ch %u: lin_configure failed (err %d)", ch, err);
		return err;
	}

	/* The commander provides the 1 kOhm bus pull-up */
	lin_commander_pullup_set(lcfg.mode == LIN_MODE_COMMANDER);

	(void)lin_set_event_callback(c->lin, lin_event_cb, c);

	err = lin_start(c->lin);
	if (err != 0 && err != -EALREADY) {
		LOG_ERR("ch %u: lin_start failed (err %d)", ch, err);
		return err;
	}

	c->table = mode->table_id;
	c->entry_count = mode->entry_count;
	c->slot = 0;
	c->paused = false;
	c->sleeping = false;
	c->error = false;
	c->ignored = false;
	c->running = true;

	if (c->role == LIN_ROLE_MASTER) {
		lin_schedule_next(c, 1U);
	}

	LOG_INF("ch %u: started, table %u, %u entries", ch, c->table, c->entry_count);

	return 0;
}

static int lin_op_set_schedule_entry(const struct device *dev, uint8_t ch, uint8_t slot,
				     const lin_usb_schedule_entry_t *entry, void *user_data)
{
	struct lin_channel *c = lin_get(ch);
	unsigned int key;

	ARG_UNUSED(dev);
	ARG_UNUSED(user_data);

	if (c == NULL) {
		return -EINVAL;
	}

	key = irq_lock();
	c->tables[entry->table_id][slot].e = *entry;
	c->tables[entry->table_id][slot].valid = true;
	irq_unlock(key);

	return 0;
}

static int lin_op_update_frame(const struct device *dev, uint8_t ch,
			       const lin_usb_schedule_entry_t *entry, void *user_data)
{
	struct lin_channel *c = lin_get(ch);
	struct lin_slot *s;
	unsigned int key;

	ARG_UNUSED(dev);
	ARG_UNUSED(user_data);

	if (c == NULL) {
		return -EINVAL;
	}

	key = irq_lock();
	s = lin_find(c, entry->table_id, entry->lin_id);
	if (s != NULL) {
		s->e = *entry;
	}
	irq_unlock(key);

	return 0;
}

static int lin_op_set_data(const struct device *dev, uint8_t ch, const lin_usb_host_frame_t *frame,
			   void *user_data)
{
	struct lin_channel *c = lin_get(ch);
	struct lin_slot *s;
	uint8_t id = frame->lin_id & LIN_ID_MASK;
	uint8_t table;
	unsigned int key;
	int ret = -ENOENT;

	ARG_UNUSED(dev);
	ARG_UNUSED(user_data);

	if (c == NULL || !c->running || c->role == LIN_ROLE_MONITOR) {
		return -EINVAL;
	}

	key = irq_lock();
	/* A table switch is requested: the host already means the new table */
	table = (c->role != LIN_ROLE_MASTER) ? 0U : c->table_pending ? c->next_table : c->table;
	s = lin_find(c, table, id);
	if (s != NULL && s->e.direction == LIN_USB_DIRECTION_PUBLISHER) {
		uint8_t dlc = MIN(frame->dlc, s->e.dlc);

		memcpy(s->e.data, frame->data, dlc);
		ret = 0;
	}
	irq_unlock(key);

	return ret;
}

static int lin_op_sleep_wakeup(const struct device *dev, uint8_t ch, uint8_t command,
			       void *user_data)
{
	struct lin_channel *c = lin_get(ch);
	int err;

	ARG_UNUSED(dev);
	ARG_UNUSED(user_data);

	if (c == NULL || !c->running) {
		return -EINVAL;
	}

	if (command == 0U) {
		/*
		 * Go to sleep: the master sends the command as soon as the running frame is
		 * over. The report comes with LIN_EVT_TX_DATA; the schedule stops if the
		 * command was transmitted.
		 */
		if (c->role == LIN_ROLE_MASTER) {
			c->sleep_pending = true;
			lin_schedule_next(c, 1U);
		} else {
			c->sleeping = true;
		}
		return 0;
	}

	c->sleep_pending = false;

	/* Wakeup, reported to the host on LIN_EVT_TX_WAKEUP */
	err = lin_wakeup_send(c->lin);

	c->sleeping = false;
	if (c->role == LIN_ROLE_MASTER) {
		/* LIN: first header 100..150 ms after the wakeup pulse */
		lin_schedule_next(c, 100U);
	}

	return err;
}

static uint8_t lin_op_get_bus_state(const struct device *dev, uint8_t ch, void *user_data)
{
	struct lin_channel *c = lin_get(ch);

	ARG_UNUSED(dev);
	ARG_UNUSED(user_data);

	if (c == NULL || !c->running) {
		return LIN_USB_BUS_STATE_STOPPED;
	}

	if (c->sleeping) {
		return LIN_USB_BUS_STATE_SLEEPING;
	}

	return c->error ? LIN_USB_BUS_STATE_ERROR : LIN_USB_BUS_STATE_OK;
}

static void lin_op_reset(const struct device *dev, void *user_data)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(user_data);

	for (size_t i = 0; i < ARRAY_SIZE(lin_channels); i++) {
		lin_channel_stop(&lin_channels[i]);
	}
}

static const struct lin_usb_ops lin_ops = {
	.configure = lin_op_configure,
	.set_mode = lin_op_set_mode,
	.set_schedule_entry = lin_op_set_schedule_entry,
	.update_frame = lin_op_update_frame,
	.set_data = lin_op_set_data,
	.sleep_wakeup = lin_op_sleep_wakeup,
	.get_bus_state = lin_op_get_bus_state,
	.reset = lin_op_reset,
};

int cannectivity_lin_init(void)
{
	if (!device_is_ready(lin_usb_dev)) {
		LOG_ERR("lin_usb device not ready");
		return -ENODEV;
	}

	int err = lin_commander_pullup_init();

	if (err != 0) {
		return err;
	}

#if LIN_HAS_LEDS
	err = lin_leds_init();
	if (err != 0) {
		return err;
	}
#endif

	for (size_t i = 0; i < ARRAY_SIZE(lin_channels); i++) {
		struct lin_channel *c = &lin_channels[i];

		if (!device_is_ready(c->lin)) {
			LOG_ERR("LIN controller %s not ready", c->lin->name);
			return -ENODEV;
		}

		k_timer_init(&c->timer, lin_timer_expiry, NULL);
	}

	return lin_usb_register(lin_usb_dev, &lin_ops, NULL);
}
