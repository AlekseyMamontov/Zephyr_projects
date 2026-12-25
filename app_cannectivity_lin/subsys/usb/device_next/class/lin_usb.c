/*
 * Copyright (c) 2026 Oleksii Mamontov <mamontov1@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 *
 * lin_usb: USB device class for the CANgaroo LindeApiDriver LIN protocol.
 *
 * Port of the transport in CANgaroo firmware/STM32G4_TinyUSB_CanLinAio
 * (Core/Src/lin_usb.c, MIT, Copyright (c) 2026 Schildkroet, see LICENSES/MIT.txt)
 * to the Zephyr USB device stack.
 * Protocol reference: CANgaroo docs/usb_interfaces.md, section "lin_usb".
 *
 * Interface: class 0xFF / subclass 0xFF / protocol 0x01, one bulk IN + one bulk OUT.
 * Control: vendor requests to the interface (bmRequestType 0x41 / 0xC1), errors STALL.
 * Bulk:    lin_usb_host_frame_t (20 bytes) both ways; every OUT packet is ACKed on IN
 *          with echo_id = LIN_USB_ECHO_ID_SET_DATA_ACK.
 */

#include <string.h>

#include <zephyr/device.h>
#include <zephyr/drivers/usb/udc.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net_buf.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/usb/usbd.h>

#include <lin_usb/lin_usb.h>

LOG_MODULE_REGISTER(lin_usb, CONFIG_USBD_LIN_USB_LOG_LEVEL);

#define DT_DRV_COMPAT lin_usb

#define LIN_USB_IN_EP_ADDR  0x83
#define LIN_USB_OUT_EP_ADDR 0x03

#define LIN_USB_ITF_CLASS    0xFF
#define LIN_USB_ITF_SUBCLASS 0xFF

/* Buffer size for bulk transfers: one full-speed bulk packet */
#define LIN_USB_BUF_SIZE 64U

/* State flag bits */
#define LIN_USB_STATE_ENABLED     0U
#define LIN_USB_STATE_IN_BUSY     1U
#define LIN_USB_STATE_ACK_PENDING 2U

#define LIN_USB_SUPPORTED_BAUDRATES                                                                \
	(LIN_USB_BAUD_1200 | LIN_USB_BAUD_2400 | LIN_USB_BAUD_4800 | LIN_USB_BAUD_9600 |           \
	 LIN_USB_BAUD_10417 | LIN_USB_BAUD_19200 | LIN_USB_BAUD_20000)

#define LIN_USB_FEATURES                                                                           \
	(LIN_USB_FEATURE_SCHEDULING | LIN_USB_FEATURE_TIMESTAMP |                                  \
	 LIN_USB_FEATURE_CUSTOM_BAUDRATE | LIN_USB_FEATURE_BUS_STATE |                             \
	 LIN_USB_FEATURE_LISTEN_ONLY | LIN_USB_FEATURE_FRAME_DIRECTIONS)

BUILD_ASSERT(sizeof(lin_usb_host_frame_t) == 20, "lin_usb_host_frame_t must be 20 bytes");
BUILD_ASSERT(sizeof(lin_usb_bus_config_t) == 20, "lin_usb_bus_config_t must be 20 bytes");
BUILD_ASSERT(sizeof(lin_usb_device_config_t) == 16, "lin_usb_device_config_t must be 16 bytes");
BUILD_ASSERT(sizeof(lin_usb_schedule_entry_t) == 16, "lin_usb_schedule_entry_t must be 16 bytes");
BUILD_ASSERT(sizeof(lin_usb_mode_t) == 4, "lin_usb_mode_t must be 4 bytes");
BUILD_ASSERT(CONFIG_USBD_LIN_USB_SCHEDULE_TABLES <= UINT8_MAX);
BUILD_ASSERT(CONFIG_USBD_LIN_USB_SCHEDULE_ENTRIES <= UINT8_MAX);

struct lin_usb_desc {
	struct usb_if_descriptor if0;
	struct usb_ep_descriptor if0_in_ep;
	struct usb_ep_descriptor if0_out_ep;
#if USBD_SUPPORTS_HIGH_SPEED
	struct usb_ep_descriptor if0_hs_in_ep;
	struct usb_ep_descriptor if0_hs_out_ep;
#endif /* USBD_SUPPORTS_HIGH_SPEED */
	struct usb_desc_header nil_desc;
};

struct lin_usb_config {
	struct lin_usb_desc *desc;
	struct usbd_class_data *c_data;
	const struct usb_desc_header *const *const fs_desc;
	const struct usb_desc_header *const *const hs_desc;
	struct net_buf_pool *pool;
	struct k_msgq *in_q;
	struct usbd_desc_node *if0_str_desc;
	uint8_t nchannels;
};

struct lin_usb_data {
	const struct device *dev;
	const struct lin_usb_ops *ops;
	void *user_data;

	atomic_t state;
	struct k_work in_work;

	/* Set-data ACK that did not fit into the IN queue yet (OUT stays un-armed) */
	lin_usb_host_frame_t ack;

	/* Bus frames lost because the IN queue was full, per channel */
	atomic_t dropped[CONFIG_USBD_LIN_USB_MAX_CHANNELS];
};

/* ------------------------------------------------------------------------- */

static uint8_t lin_usb_get_in_ep(struct usbd_class_data *const c_data)
{
	const struct device *dev = usbd_class_get_private(c_data);
	const struct lin_usb_config *config = dev->config;

#if USBD_SUPPORTS_HIGH_SPEED
	if (usbd_bus_speed(usbd_class_get_ctx(c_data)) == USBD_SPEED_HS) {
		return config->desc->if0_hs_in_ep.bEndpointAddress;
	}
#endif /* USBD_SUPPORTS_HIGH_SPEED */

	return config->desc->if0_in_ep.bEndpointAddress;
}

static uint8_t lin_usb_get_out_ep(struct usbd_class_data *const c_data)
{
	const struct device *dev = usbd_class_get_private(c_data);
	const struct lin_usb_config *config = dev->config;

#if USBD_SUPPORTS_HIGH_SPEED
	if (usbd_bus_speed(usbd_class_get_ctx(c_data)) == USBD_SPEED_HS) {
		return config->desc->if0_hs_out_ep.bEndpointAddress;
	}
#endif /* USBD_SUPPORTS_HIGH_SPEED */

	return config->desc->if0_out_ep.bEndpointAddress;
}

static struct net_buf *lin_usb_buf_alloc(const struct lin_usb_config *config, uint8_t ep)
{
	struct net_buf *buf;
	struct udc_buf_info *bi;

	buf = net_buf_alloc(config->pool, K_NO_WAIT);
	if (buf == NULL) {
		return NULL;
	}

	bi = udc_get_buf_info(buf);
	memset(bi, 0, sizeof(*bi));
	bi->ep = ep;

	return buf;
}

/* Arm the bulk OUT endpoint for the next "set frame" packet */
static int lin_usb_out_start(struct usbd_class_data *const c_data)
{
	const struct device *dev = usbd_class_get_private(c_data);
	const struct lin_usb_config *config = dev->config;
	struct lin_usb_data *data = dev->data;
	struct net_buf *buf;
	int err;

	if (!atomic_test_bit(&data->state, LIN_USB_STATE_ENABLED)) {
		return -EPERM;
	}

	buf = lin_usb_buf_alloc(config, lin_usb_get_out_ep(c_data));
	if (buf == NULL) {
		LOG_ERR("no buffer for OUT transfer");
		return -ENOMEM;
	}

	err = usbd_ep_enqueue(c_data, buf);
	if (err != 0) {
		LOG_ERR("failed to enqueue OUT buffer (err %d)", err);
		net_buf_unref(buf);
	}

	return err;
}

/* Send the oldest queued frame on bulk IN, if the endpoint is free */
static void lin_usb_in_work_handler(struct k_work *work)
{
	struct lin_usb_data *data = CONTAINER_OF(work, struct lin_usb_data, in_work);
	const struct device *dev = data->dev;
	const struct lin_usb_config *config = dev->config;
	struct usbd_class_data *c_data = config->c_data;
	lin_usb_host_frame_t frame;
	struct net_buf *buf;
	int err;

	if (!atomic_test_bit(&data->state, LIN_USB_STATE_ENABLED)) {
		return;
	}

	/* A held set-data ACK goes first; only then accept the next OUT packet */
	if (atomic_test_bit(&data->state, LIN_USB_STATE_ACK_PENDING)) {
		if (k_msgq_put(config->in_q, &data->ack, K_NO_WAIT) == 0) {
			atomic_clear_bit(&data->state, LIN_USB_STATE_ACK_PENDING);
			(void)lin_usb_out_start(c_data);
		}
	}

	if (atomic_test_and_set_bit(&data->state, LIN_USB_STATE_IN_BUSY)) {
		return;
	}

	if (k_msgq_peek(config->in_q, &frame) != 0) {
		atomic_clear_bit(&data->state, LIN_USB_STATE_IN_BUSY);
		return;
	}

	buf = lin_usb_buf_alloc(config, lin_usb_get_in_ep(c_data));
	if (buf == NULL) {
		/* Retried when a buffer completes (request callback) */
		atomic_clear_bit(&data->state, LIN_USB_STATE_IN_BUSY);
		return;
	}

	net_buf_add_mem(buf, &frame, sizeof(frame));

	err = usbd_ep_enqueue(c_data, buf);
	if (err != 0) {
		LOG_ERR("failed to enqueue IN buffer (err %d)", err);
		net_buf_unref(buf);
		atomic_clear_bit(&data->state, LIN_USB_STATE_IN_BUSY);
		return;
	}

	/* The frame leaves the queue only once its transfer is running */
	(void)k_msgq_get(config->in_q, &frame, K_NO_WAIT);
}

/* Bulk OUT "set frame" from the host */
static void lin_usb_handle_set_frame(const struct device *dev, struct net_buf *buf)
{
	const struct lin_usb_config *config = dev->config;
	struct lin_usb_data *data = dev->data;
	struct usbd_class_data *c_data = config->c_data;
	lin_usb_host_frame_t ack;
	bool ok = false;

	if (buf->len == sizeof(lin_usb_host_frame_t)) {
		/* Echo the packet back so the host can match the ACK */
		memcpy(&ack, buf->data, sizeof(ack));

		if (ack.channel < config->nchannels && ack.dlc >= 1U && ack.dlc <= 8U &&
		    data->ops != NULL && data->ops->set_data != NULL) {
			ok = data->ops->set_data(dev, ack.channel, &ack, data->user_data) == 0;
		}
	} else {
		/* Short/long packet: nothing in it can be trusted */
		memset(&ack, 0, sizeof(ack));
	}

	ack.echo_id = sys_cpu_to_le32(LIN_USB_ECHO_ID_SET_DATA_ACK);
	ack.timestamp_ms = sys_cpu_to_le32(k_uptime_get_32());
	ack.flags = ok ? 0U : LIN_USB_FRAME_FLAG_ERROR;

	if (k_msgq_put(config->in_q, &ack, K_NO_WAIT) != 0) {
		/* IN queue full: hold the ACK, leave OUT un-armed (host is NAKed) */
		data->ack = ack;
		atomic_set_bit(&data->state, LIN_USB_STATE_ACK_PENDING);
	} else {
		(void)lin_usb_out_start(c_data);
	}

	k_work_submit(&data->in_work);
}

static int lin_usb_request(struct usbd_class_data *const c_data, struct net_buf *buf, int err)
{
	const struct device *dev = usbd_class_get_private(c_data);
	struct lin_usb_data *data = dev->data;
	struct udc_buf_info *bi = udc_get_buf_info(buf);
	uint8_t ep = bi->ep;

	if (ep == lin_usb_get_in_ep(c_data)) {
		net_buf_unref(buf);
		atomic_clear_bit(&data->state, LIN_USB_STATE_IN_BUSY);
		if (err != 0 && err != -ECONNABORTED) {
			LOG_ERR("IN transfer failed (err %d)", err);
		}
		k_work_submit(&data->in_work);
		return 0;
	}

	if (ep == lin_usb_get_out_ep(c_data)) {
		if (err != 0) {
			if (err != -ECONNABORTED) {
				LOG_ERR("OUT transfer failed (err %d)", err);
			}
			net_buf_unref(buf);
			return 0;
		}

		if (atomic_test_bit(&data->state, LIN_USB_STATE_ENABLED)) {
			lin_usb_handle_set_frame(dev, buf);
		}

		net_buf_unref(buf);
		return 0;
	}

	LOG_WRN("request complete for unsupported ep 0x%02x", ep);
	return usbd_ep_buf_free(usbd_class_get_ctx(c_data), buf);
}

/* ------------------------------------------------------------------------- */
/* Control requests                                                          */

static size_t lin_usb_out_req_len(uint8_t bRequest)
{
	switch (bRequest) {
	case LIN_USB_BREQ_HOST_FORMAT:
		return sizeof(lin_usb_host_config_t);
	case LIN_USB_BREQ_BAUDRATE:
		return sizeof(lin_usb_bus_config_t);
	case LIN_USB_BREQ_MODE:
		return sizeof(lin_usb_mode_t);
	case LIN_USB_BREQ_IDENTIFY:
		return 0;
	case LIN_USB_BREQ_FRAME_CONFIG:
	case LIN_USB_BREQ_SCHEDULE:
		return sizeof(lin_usb_schedule_entry_t);
	case LIN_USB_BREQ_SLEEP_WAKEUP:
		return sizeof(lin_usb_sleep_wakeup_t);
	default:
		return SIZE_MAX;
	}
}

static bool lin_usb_entry_valid(const lin_usb_schedule_entry_t *e)
{
	if (e->table_id >= CONFIG_USBD_LIN_USB_SCHEDULE_TABLES || e->dlc > 8U ||
	    e->direction > LIN_USB_DIRECTION_SUBSCRIBER_AUTO_LENGTH) {
		return false;
	}

	/* A disabled entry and a response of unknown length need no data length */
	return e->dlc >= 1U || e->direction == LIN_USB_DIRECTION_DISABLED ||
	       e->direction == LIN_USB_DIRECTION_SUBSCRIBER_AUTO_LENGTH;
}

/* SETUP stage of a host -> device request: reject before the data stage */
static int lin_usb_control_to_dev_setup(const struct device *dev,
					const struct usb_setup_packet *const setup)
{
	const struct lin_usb_config *config = dev->config;
	uint8_t ch = setup->wValue & 0xFFU;
	size_t len = lin_usb_out_req_len(setup->bRequest);

	if (len == SIZE_MAX) {
		LOG_WRN("unsupported OUT request %u", setup->bRequest);
		return -ENOTSUP;
	}

	if (setup->wLength != len) {
		LOG_WRN("request %u: wLength %u, expected %u", setup->bRequest, setup->wLength,
			(unsigned int)len);
		return -EINVAL;
	}

	/* HOST_FORMAT ignores the channel */
	if (setup->bRequest != LIN_USB_BREQ_HOST_FORMAT && ch >= config->nchannels) {
		return -EINVAL;
	}

	if (setup->bRequest == LIN_USB_BREQ_SCHEDULE &&
	    (setup->wValue >> 8) >= CONFIG_USBD_LIN_USB_SCHEDULE_ENTRIES) {
		return -EINVAL;
	}

	return 0;
}

static int lin_usb_control_to_dev(struct usbd_class_data *const c_data,
				  const struct usb_setup_packet *const setup,
				  const struct net_buf *const buf)
{
	const struct device *dev = usbd_class_get_private(c_data);
	const struct lin_usb_config *config = dev->config;
	struct lin_usb_data *data = dev->data;
	const struct lin_usb_ops *ops = data->ops;
	uint8_t ch = setup->wValue & 0xFFU;
	int err;

	if (setup->RequestType.recipient != USB_REQTYPE_RECIPIENT_INTERFACE) {
		return -ENOTSUP;
	}

	if (buf == NULL) {
		/* SETUP stage (or a request without data stage) */
		err = lin_usb_control_to_dev_setup(dev, setup);
		if (err != 0 || setup->wLength != 0) {
			return err;
		}

		if (setup->bRequest == LIN_USB_BREQ_IDENTIFY) {
			if (ops != NULL && ops->identify != NULL) {
				ops->identify(dev, ch, data->user_data);
			}
		}

		return 0;
	}

	/* DATA stage */
	if (buf->len != lin_usb_out_req_len(setup->bRequest) ||
	    (setup->bRequest != LIN_USB_BREQ_HOST_FORMAT && ch >= config->nchannels)) {
		return -EINVAL;
	}

	switch (setup->bRequest) {
	case LIN_USB_BREQ_HOST_FORMAT:
		/* Value ignored, as in gs_usb */
		return 0;

	case LIN_USB_BREQ_BAUDRATE: {
		lin_usb_bus_config_t cfg;

		memcpy(&cfg, buf->data, sizeof(cfg));
		LOG_DBG("ch %u: baudrate %u, version %u, flags 0x%02x", ch,
			sys_le32_to_cpu(cfg.baudrate), cfg.lin_version, cfg.flags);

		return (ops != NULL && ops->configure != NULL)
			       ? ops->configure(dev, ch, &cfg, data->user_data)
			       : 0;
	}

	case LIN_USB_BREQ_MODE: {
		lin_usb_mode_t mode;

		memcpy(&mode, buf->data, sizeof(mode));
		if (mode.mode > LIN_USB_MODE_PAUSE) {
			return -EINVAL;
		}

		if (mode.mode == LIN_USB_MODE_START &&
		    (mode.table_id >= CONFIG_USBD_LIN_USB_SCHEDULE_TABLES ||
		     mode.entry_count > CONFIG_USBD_LIN_USB_SCHEDULE_ENTRIES)) {
			return -EINVAL;
		}

		LOG_DBG("ch %u: mode %u, table %u, entries %u", ch, mode.mode, mode.table_id,
			mode.entry_count);

		return (ops != NULL && ops->set_mode != NULL)
			       ? ops->set_mode(dev, ch, &mode, data->user_data)
			       : 0;
	}

	case LIN_USB_BREQ_FRAME_CONFIG: {
		lin_usb_schedule_entry_t entry;

		memcpy(&entry, buf->data, sizeof(entry));
		if (!lin_usb_entry_valid(&entry)) {
			return -EINVAL;
		}

		return (ops != NULL && ops->update_frame != NULL)
			       ? ops->update_frame(dev, ch, &entry, data->user_data)
			       : 0;
	}

	case LIN_USB_BREQ_SCHEDULE: {
		lin_usb_schedule_entry_t entry;
		uint8_t slot = setup->wValue >> 8;

		memcpy(&entry, buf->data, sizeof(entry));
		if (slot >= CONFIG_USBD_LIN_USB_SCHEDULE_ENTRIES || !lin_usb_entry_valid(&entry)) {
			return -EINVAL;
		}

		LOG_DBG("ch %u: table %u slot %u id 0x%02x dir %u dlc %u period %u", ch,
			entry.table_id, slot, entry.lin_id, entry.direction, entry.dlc,
			sys_le16_to_cpu(entry.period_ms));

		return (ops != NULL && ops->set_schedule_entry != NULL)
			       ? ops->set_schedule_entry(dev, ch, slot, &entry, data->user_data)
			       : 0;
	}

	case LIN_USB_BREQ_SLEEP_WAKEUP: {
		lin_usb_sleep_wakeup_t sw;

		memcpy(&sw, buf->data, sizeof(sw));
		if (sw.command > 1U) {
			return -EINVAL;
		}

		return (ops != NULL && ops->sleep_wakeup != NULL)
			       ? ops->sleep_wakeup(dev, ch, sw.command, data->user_data)
			       : 0;
	}

	default:
		return -ENOTSUP;
	}
}

static struct net_buf *lin_usb_ctrl_in(struct usbd_class_data *const c_data,
				       const struct usb_setup_packet *const setup,
				       const void *src, size_t len)
{
	struct net_buf *buf;

	if (setup->wLength < len) {
		LOG_WRN("request %u: wLength %u too short (%u)", setup->bRequest, setup->wLength,
			(unsigned int)len);
		return NULL;
	}

	buf = usbd_ep_ctrl_data_in_alloc(usbd_class_get_ctx(c_data), len);
	if (buf == NULL) {
		LOG_ERR("failed to allocate control IN buffer");
		return NULL;
	}

	net_buf_add_mem(buf, src, len);

	return buf;
}

static struct net_buf *lin_usb_control_to_host(struct usbd_class_data *const c_data,
					       const struct usb_setup_packet *const setup)
{
	const struct device *dev = usbd_class_get_private(c_data);
	const struct lin_usb_config *config = dev->config;
	struct lin_usb_data *data = dev->data;
	uint8_t ch = setup->wValue & 0xFFU;

	if (setup->RequestType.recipient != USB_REQTYPE_RECIPIENT_INTERFACE) {
		return NULL;
	}

	switch (setup->bRequest) {
	case LIN_USB_BREQ_DEVICE_CONFIG: {
		lin_usb_device_config_t dc = {
			.schedule_tables = CONFIG_USBD_LIN_USB_SCHEDULE_TABLES,
			.supported_baudrates = LIN_USB_SUPPORTED_BAUDRATES,
			.schedule_entries = CONFIG_USBD_LIN_USB_SCHEDULE_ENTRIES,
			.icount = config->nchannels - 1U,
			.sw_version = sys_cpu_to_le32(CONFIG_USBD_LIN_USB_SW_VERSION),
			.hw_version = sys_cpu_to_le32(CONFIG_USBD_LIN_USB_HW_VERSION),
			.features = sys_cpu_to_le32(LIN_USB_FEATURES),
		};

		return lin_usb_ctrl_in(c_data, setup, &dc, sizeof(dc));
	}

	case LIN_USB_BREQ_TIMESTAMP: {
		uint32_t ts = sys_cpu_to_le32(k_uptime_get_32());

		return lin_usb_ctrl_in(c_data, setup, &ts, sizeof(ts));
	}

	case LIN_USB_BREQ_BUS_STATE: {
		lin_usb_bus_state_t bs = {0};
		atomic_val_t dropped;

		if (ch >= config->nchannels) {
			return NULL;
		}

		bs.state = (data->ops != NULL && data->ops->get_bus_state != NULL)
				   ? data->ops->get_bus_state(dev, ch, data->user_data)
				   : LIN_USB_BUS_STATE_STOPPED;
		dropped = atomic_get(&data->dropped[ch]);
		bs.dropped = sys_cpu_to_le16(MIN(dropped, UINT16_MAX));

		return lin_usb_ctrl_in(c_data, setup, &bs, sizeof(bs));
	}

	default:
		LOG_WRN("unsupported IN request %u", setup->bRequest);
		return NULL;
	}
}

/* ------------------------------------------------------------------------- */
/* Class instance life cycle                                                 */

static void lin_usb_enable(struct usbd_class_data *const c_data)
{
	const struct device *dev = usbd_class_get_private(c_data);
	struct lin_usb_data *data = dev->data;
	int err;

	atomic_set_bit(&data->state, LIN_USB_STATE_ENABLED);

	err = lin_usb_out_start(c_data);
	if (err != 0) {
		LOG_ERR("failed to start OUT transfer (err %d)", err);
	}

	/* Frames reported before the host configured the device go out now */
	k_work_submit(&data->in_work);

	LOG_DBG("enabled");
}

static void lin_usb_disable(struct usbd_class_data *const c_data)
{
	const struct device *dev = usbd_class_get_private(c_data);
	const struct lin_usb_config *config = dev->config;
	struct lin_usb_data *data = dev->data;
	struct usbd_context *uds_ctx = usbd_class_get_ctx(c_data);

	atomic_clear_bit(&data->state, LIN_USB_STATE_ENABLED);

	/* The host session ended without MODE STOP: stop the channels */
	if (data->ops != NULL && data->ops->reset != NULL) {
		data->ops->reset(dev, data->user_data);
	}

	(void)usbd_ep_dequeue(uds_ctx, lin_usb_get_in_ep(c_data));
	(void)usbd_ep_dequeue(uds_ctx, lin_usb_get_out_ep(c_data));
	(void)k_work_cancel(&data->in_work);

	k_msgq_purge(config->in_q);
	atomic_clear_bit(&data->state, LIN_USB_STATE_ACK_PENDING);
	atomic_clear_bit(&data->state, LIN_USB_STATE_IN_BUSY);

	for (size_t i = 0; i < ARRAY_SIZE(data->dropped); i++) {
		atomic_clear(&data->dropped[i]);
	}

	LOG_DBG("disabled");
}

static const void *lin_usb_get_desc(struct usbd_class_data *const c_data,
				    const enum usbd_speed speed)
{
	const struct device *dev = usbd_class_get_private(c_data);
	const struct lin_usb_config *config = dev->config;

#if USBD_SUPPORTS_HIGH_SPEED
	if (speed == USBD_SPEED_HS) {
		return config->hs_desc;
	}
#endif /* USBD_SUPPORTS_HIGH_SPEED */

	return config->fs_desc;
}

static int lin_usb_init(struct usbd_class_data *c_data)
{
	const struct device *dev = usbd_class_get_private(c_data);
	const struct lin_usb_config *config = dev->config;
	struct usbd_context *uds_ctx = usbd_class_get_ctx(c_data);
	int err;

	if (config->if0_str_desc != NULL) {
		err = usbd_add_descriptor(uds_ctx, config->if0_str_desc);
		if (err != 0 && err != -EALREADY) {
			LOG_ERR("failed to add interface string descriptor (err %d)", err);
		} else {
			config->desc->if0.iInterface = usbd_str_desc_get_idx(config->if0_str_desc);
		}
	}

	LOG_DBG("initialized, interface %u", config->desc->if0.bInterfaceNumber);

	return 0;
}

static int lin_usb_preinit(const struct device *dev)
{
	struct lin_usb_data *data = dev->data;

	data->dev = dev;
	k_work_init(&data->in_work, lin_usb_in_work_handler);

	return 0;
}

/* ------------------------------------------------------------------------- */
/* Public API                                                                */

int lin_usb_register(const struct device *dev, const struct lin_usb_ops *ops, void *user_data)
{
	struct lin_usb_data *data = dev->data;

	data->user_data = user_data;
	data->ops = ops;

	return 0;
}

uint8_t lin_usb_get_channel_count(const struct device *dev)
{
	const struct lin_usb_config *config = dev->config;

	return config->nchannels;
}

int lin_usb_report_frame(const struct device *dev, const lin_usb_host_frame_t *frame)
{
	const struct lin_usb_config *config = dev->config;
	struct lin_usb_data *data = dev->data;
	lin_usb_host_frame_t f = *frame;

	if (f.channel >= config->nchannels) {
		return -EINVAL;
	}

	f.echo_id = sys_cpu_to_le32(LIN_USB_ECHO_ID_RX);
	if (f.timestamp_ms == 0U) {
		f.timestamp_ms = sys_cpu_to_le32(k_uptime_get_32());
	}

	if (k_msgq_put(config->in_q, &f, K_NO_WAIT) != 0) {
		atomic_inc(&data->dropped[f.channel]);
		return -ENOMEM;
	}

	k_work_submit(&data->in_work);

	return 0;
}

/* ------------------------------------------------------------------------- */

static const struct usbd_class_api lin_usb_api = {
	.control_to_dev = lin_usb_control_to_dev,
	.control_to_host = lin_usb_control_to_host,
	.request = lin_usb_request,
	.enable = lin_usb_enable,
	.disable = lin_usb_disable,
	.get_desc = lin_usb_get_desc,
	.init = lin_usb_init,
};

#define LIN_USB_EP_DESC(addr, mps)                                                                 \
	{                                                                                          \
		.bLength = sizeof(struct usb_ep_descriptor),                                       \
		.bDescriptorType = USB_DESC_ENDPOINT,                                              \
		.bEndpointAddress = (addr),                                                        \
		.bmAttributes = USB_EP_TYPE_BULK,                                                  \
		.wMaxPacketSize = sys_cpu_to_le16(mps),                                            \
		.bInterval = 0x00,                                                                 \
	}

#define LIN_USB_DEFINE_DESCRIPTOR(n)                                                               \
	static struct lin_usb_desc lin_usb_desc_##n = {                                            \
		.if0 = {                                                                           \
			.bLength = sizeof(struct usb_if_descriptor),                               \
			.bDescriptorType = USB_DESC_INTERFACE,                                     \
			.bInterfaceNumber = 0,                                                     \
			.bAlternateSetting = 0,                                                    \
			.bNumEndpoints = 2,                                                        \
			.bInterfaceClass = LIN_USB_ITF_CLASS,                                      \
			.bInterfaceSubClass = LIN_USB_ITF_SUBCLASS,                                \
			.bInterfaceProtocol = LIN_USB_ITF_PROTOCOL,                                \
			.iInterface = 0,                                                           \
		},                                                                                 \
		.if0_in_ep = LIN_USB_EP_DESC(LIN_USB_IN_EP_ADDR, 64U),                             \
		.if0_out_ep = LIN_USB_EP_DESC(LIN_USB_OUT_EP_ADDR, 64U),                           \
		IF_ENABLED(USBD_SUPPORTS_HIGH_SPEED, (                                             \
		.if0_hs_in_ep = LIN_USB_EP_DESC(LIN_USB_IN_EP_ADDR, 512U),                         \
		.if0_hs_out_ep = LIN_USB_EP_DESC(LIN_USB_OUT_EP_ADDR, 512U),))                     \
		.nil_desc = {                                                                      \
			.bLength = 0,                                                              \
			.bDescriptorType = 0,                                                      \
		},                                                                                 \
	};                                                                                         \
                                                                                                   \
	static const struct usb_desc_header *const lin_usb_fs_desc_##n[] = {                       \
		(struct usb_desc_header *)&lin_usb_desc_##n.if0,                                   \
		(struct usb_desc_header *)&lin_usb_desc_##n.if0_in_ep,                             \
		(struct usb_desc_header *)&lin_usb_desc_##n.if0_out_ep,                            \
		(struct usb_desc_header *)&lin_usb_desc_##n.nil_desc,                              \
	};                                                                                         \
                                                                                                   \
	IF_ENABLED(USBD_SUPPORTS_HIGH_SPEED, (                                                     \
	static const struct usb_desc_header *const lin_usb_hs_desc_##n[] = {                       \
		(struct usb_desc_header *)&lin_usb_desc_##n.if0,                                   \
		(struct usb_desc_header *)&lin_usb_desc_##n.if0_hs_in_ep,                          \
		(struct usb_desc_header *)&lin_usb_desc_##n.if0_hs_out_ep,                         \
		(struct usb_desc_header *)&lin_usb_desc_##n.nil_desc,                              \
	};))

#define LIN_USB_NCHANNELS(n) DT_INST_PROP_LEN_OR(n, lin_controllers, 1)

#define USBD_LIN_USB_DT_DEVICE_DEFINE(n)                                                           \
	BUILD_ASSERT(LIN_USB_NCHANNELS(n) <= CONFIG_USBD_LIN_USB_MAX_CHANNELS,                     \
		     "too many lin-controllers, raise CONFIG_USBD_LIN_USB_MAX_CHANNELS");          \
                                                                                                   \
	LIN_USB_DEFINE_DESCRIPTOR(n);                                                              \
                                                                                                   \
	USBD_DEFINE_CLASS(lin_usb_##n, &lin_usb_api, (void *)DEVICE_DT_GET(DT_DRV_INST(n)), NULL); \
                                                                                                   \
	UDC_BUF_POOL_DEFINE(lin_usb_pool_##n, CONFIG_USBD_LIN_USB_POOL_SIZE, LIN_USB_BUF_SIZE,     \
			    sizeof(struct udc_buf_info), NULL);                                    \
                                                                                                   \
	K_MSGQ_DEFINE(lin_usb_in_q_##n, sizeof(lin_usb_host_frame_t),                              \
		      CONFIG_USBD_LIN_USB_IN_QUEUE_SIZE, 4);                                       \
                                                                                                   \
	IF_ENABLED(DT_INST_NODE_HAS_PROP(n, label), (                                              \
		USBD_DESC_STRING_DEFINE(lin_usb_if0_str_desc_##n, DT_INST_PROP(n, label),          \
					USBD_DUT_STRING_INTERFACE);))                              \
                                                                                                   \
	static struct lin_usb_data lin_usb_data_##n;                                               \
                                                                                                   \
	static const struct lin_usb_config lin_usb_config_##n = {                                  \
		.desc = &lin_usb_desc_##n,                                                         \
		.c_data = &lin_usb_##n,                                                            \
		.fs_desc = lin_usb_fs_desc_##n,                                                    \
		IF_ENABLED(USBD_SUPPORTS_HIGH_SPEED, (                                             \
		.hs_desc = lin_usb_hs_desc_##n,))                                                  \
		.pool = &lin_usb_pool_##n,                                                         \
		.in_q = &lin_usb_in_q_##n,                                                         \
		IF_ENABLED(DT_INST_NODE_HAS_PROP(n, label), (                                      \
		.if0_str_desc = &lin_usb_if0_str_desc_##n,))                                       \
		.nchannels = LIN_USB_NCHANNELS(n),                                                 \
	};                                                                                         \
                                                                                                   \
	DEVICE_DT_INST_DEFINE(n, lin_usb_preinit, NULL, &lin_usb_data_##n, &lin_usb_config_##n,    \
			      POST_KERNEL, CONFIG_USBD_LIN_USB_INIT_PRIORITY, NULL);

DT_INST_FOREACH_STATUS_OKAY(USBD_LIN_USB_DT_DEVICE_DEFINE);
