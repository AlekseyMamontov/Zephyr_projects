/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Internal CAN bus on the ESP32-S3 (TWAI, classic CAN 1 Mbit/s).
 * Protocol: common/include/multi_canbridge_protocol.h.
 *
 *   standard 0x000          commands sent by this ESP32
 *   extended 0x00000001..3  replies from MCU1..MCU3, or encoded mirror frames
 *                           (data[0] = 0xE0 / 0xE1 / 0xE8)
 *   anything else           mirror traffic, copied 1:1 from the external bus
 *
 * Identifiers are spelled out in full (project naming rule).
 */

#include <stdio.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/can.h>
#include <zephyr/logging/log.h>

#include <multi_canbridge_protocol.h>
#include "can_bus.h"
#include "gvret_server.h"
#include "gs_usb_device.h"
#include "usbip_server.h"

LOG_MODULE_REGISTER(app_can, LOG_LEVEL_INF);

#define FRAME_LOG_LENGTH    16      /* last frames kept for the page */
#define CHANNEL_UNKNOWN     0xFFu

static const struct device *const internal_can_device =
	DEVICE_DT_GET(DT_ALIAS(can_internal));

enum logged_frame_kind {
	LOGGED_COMMAND,     /* standard 0x000 (sent by us)                     */
	LOGGED_REPLY,       /* reply of a node                                 */
	LOGGED_MIRROR,      /* external frame, direct or rebuilt from 2 parts  */
	LOGGED_OTHER,       /* extended 0x00000000 or a broken encoded frame   */
};

struct logged_frame {
	uint32_t time_ms;
	uint8_t kind;               /* enum logged_frame_kind */
	uint8_t node;               /* reply / mirror: source node 1..3, 0 = unknown */
	uint8_t channel;            /* mirror: 0 = A, 1 = B, CHANNEL_UNKNOWN */
	bool transmitted;           /* true = sent by this ESP32 */
	bool extended_id;
	bool remote;
	uint32_t identifier;
	uint8_t data_length;
	uint8_t data[8];
};

struct node_state {
	bool seen;                  /* at least one reply received */
	uint32_t last_reply_ms;
	uint8_t last_opcode;
	uint8_t last_result;
	uint8_t flags;              /* MULTI_CANBRIDGE_FLAG_* */
	uint8_t firmware_version;
	uint16_t forwarded_a;
	uint16_t forwarded_b;

	/* encoded mirror frame waiting for its part two */
	bool waiting_for_part_two;
	struct logged_frame pending_mirror;
};

static struct k_spinlock state_lock;
static struct node_state nodes[MULTI_CANBRIDGE_NODE_COUNT];
static struct logged_frame frame_log[FRAME_LOG_LENGTH];
static uint32_t frame_log_next;
static uint32_t frames_received;
static uint32_t mirror_frames_received;
static uint32_t frames_sent;
static uint32_t frames_send_failed;

/* Which node/channel is mirroring right now, learned from the replies.
 * Direct mirror frames carry no source, so this is how the page labels them. */
static uint8_t mirror_source_node;          /* 0 = nobody */
static uint8_t mirror_source_channel = CHANNEL_UNKNOWN;

/* reserved ID code (part one, data[1] bits 7..5) -> the external frame's ID */
static const struct {
	bool extended_id;
	uint32_t identifier;
} reserved_identifiers[] = {
	{ false, 0x000 },
	{ true,  0x00000000 }, { true, 0x00000001 },
	{ true,  0x00000002 }, { true, 0x00000003 },
};

/* GVRET bus number of a logged frame: the mirror source if known, otherwise the
 * internal bus itself. */
static uint8_t gvret_bus_of(const struct logged_frame *entry)
{
	if (entry->kind == LOGGED_MIRROR && entry->node >= 1 &&
	    entry->node <= MULTI_CANBRIDGE_NODE_COUNT && entry->channel <= 1) {
		return (uint8_t)((entry->node - 1) * 2 + entry->channel);
	}
	return GVRET_BUS_INTERNAL;
}

/* Append to the page log and hand the frame to the GVRET stream.
 * Call with state_lock held. */
static void log_append_locked(const struct logged_frame *entry)
{
	gvret_server_offer_frame(entry->identifier, entry->extended_id, entry->data,
				 entry->data_length, gvret_bus_of(entry));

	/* the virtual gs_usb channel carries the mirror stream only */
	if (entry->kind == LOGGED_MIRROR) {
		gs_usb_device_offer_frame(entry->identifier, entry->extended_id, entry->remote,
					  entry->data, entry->data_length);
	}

	frame_log[frame_log_next % FRAME_LOG_LENGTH] = *entry;
	frame_log[frame_log_next % FRAME_LOG_LENGTH].time_ms = k_uptime_get_32();
	frame_log_next++;
}

static void log_raw_frame_locked(const struct can_frame *frame, uint8_t kind, uint8_t node,
				 uint8_t channel, bool transmitted)
{
	struct logged_frame entry = {
		.kind = kind,
		.node = node,
		.channel = channel,
		.transmitted = transmitted,
		.extended_id = (frame->flags & CAN_FRAME_IDE) != 0,
		.remote = (frame->flags & CAN_FRAME_RTR) != 0,
		.identifier = frame->id,
		.data_length = MIN(frame->dlc, 8),
	};

	memcpy(entry.data, frame->data, entry.data_length);
	log_append_locked(&entry);
}

/* ---- frames from a node (extended 0x00000001..3). Lock held. ---- */

static void handle_reply_locked(uint8_t node, const struct can_frame *frame)
{
	struct node_state *state = &nodes[node - 1];

	if (frame->dlc < 8) {
		log_raw_frame_locked(frame, LOGGED_OTHER, node, CHANNEL_UNKNOWN, false);
		return;
	}

	state->seen = true;
	state->last_reply_ms = k_uptime_get_32();
	state->last_opcode = frame->data[0];
	state->last_result = frame->data[1];
	state->flags = frame->data[2];
	state->firmware_version = frame->data[3];
	state->forwarded_a = (uint16_t)(frame->data[4] | (frame->data[5] << 8));
	state->forwarded_b = (uint16_t)(frame->data[6] | (frame->data[7] << 8));

	/* keep track of who is mirroring */
	uint8_t mirrored = (state->flags & MULTI_CANBRIDGE_FLAG_MIRROR_MASK) >>
			   MULTI_CANBRIDGE_FLAG_MIRROR_SHIFT;

	if (mirrored != MULTI_CANBRIDGE_MIRROR_OFF) {
		mirror_source_node = node;
		mirror_source_channel = mirrored - 1;   /* 1 = A -> 0, 2 = B -> 1 */
	} else if (mirror_source_node == node) {
		mirror_source_node = 0;
		mirror_source_channel = CHANNEL_UNKNOWN;
	}

	log_raw_frame_locked(frame, LOGGED_REPLY, node, CHANNEL_UNKNOWN, false);
}

static void handle_mirror_part_one_locked(uint8_t node, const struct can_frame *frame)
{
	struct node_state *state = &nodes[node - 1];

	if (frame->dlc < 2) {
		log_raw_frame_locked(frame, LOGGED_OTHER, node, CHANNEL_UNKNOWN, false);
		return;
	}

	uint8_t code = frame->data[1] >> MULTI_CANBRIDGE_MIRROR_CODE_SHIFT;
	uint8_t data_length = MIN(frame->data[1] & MULTI_CANBRIDGE_MIRROR_LENGTH_MASK, 8);

	if (code >= ARRAY_SIZE(reserved_identifiers)) {
		log_raw_frame_locked(frame, LOGGED_OTHER, node, CHANNEL_UNKNOWN, false);
		return;
	}

	struct logged_frame *pending = &state->pending_mirror;

	*pending = (struct logged_frame){
		.kind = LOGGED_MIRROR,
		.node = node,
		.channel = frame->data[0] & 1u,
		.extended_id = reserved_identifiers[code].extended_id,
		.remote = (frame->data[1] & MULTI_CANBRIDGE_MIRROR_REMOTE_BIT) != 0,
		.identifier = reserved_identifiers[code].identifier,
		.data_length = data_length,
	};
	memcpy(pending->data, &frame->data[2], MIN(data_length, 6u));
	mirror_frames_received++;

	if (data_length <= 6) {
		state->waiting_for_part_two = false;
		log_append_locked(pending);                  /* complete in one frame */
	} else {
		state->waiting_for_part_two = true;
	}
}

static void handle_mirror_part_two_locked(uint8_t node, const struct can_frame *frame)
{
	struct node_state *state = &nodes[node - 1];
	struct logged_frame *pending = &state->pending_mirror;

	if (!state->waiting_for_part_two || frame->dlc < 1u + (pending->data_length - 6u)) {
		log_raw_frame_locked(frame, LOGGED_OTHER, node, CHANNEL_UNKNOWN, false);
		return;
	}

	memcpy(&pending->data[6], &frame->data[1], pending->data_length - 6u);
	state->waiting_for_part_two = false;
	log_append_locked(pending);
}

/* Runs directly in the CAN driver's receive interrupt: a few copies under a
 * spinlock, no worker thread (a busy worker above the HTTP server's priority
 * starved the web server while mirror traffic was flowing). */
static void on_frame_received(const struct device *device, struct can_frame *frame,
			      void *user_data)
{
	ARG_UNUSED(device);
	ARG_UNUSED(user_data);

	bool extended_id = (frame->flags & CAN_FRAME_IDE) != 0;
	k_spinlock_key_t key = k_spin_lock(&state_lock);

	frames_received++;

	if (!extended_id && frame->id == MULTI_CANBRIDGE_COMMAND_IDENTIFIER) {
		/* a command from another master; we never receive our own frames */
		log_raw_frame_locked(frame, LOGGED_COMMAND, 0, CHANNEL_UNKNOWN, false);

	} else if (extended_id && frame->id >= MULTI_CANBRIDGE_REPLY_IDENTIFIER(1) &&
		   frame->id <= MULTI_CANBRIDGE_REPLY_IDENTIFIER(MULTI_CANBRIDGE_NODE_COUNT)) {
		uint8_t node = (uint8_t)frame->id;
		uint8_t first_byte = frame->dlc > 0 ? frame->data[0] : 0;

		if ((first_byte & 0xFEu) == MULTI_CANBRIDGE_MIRROR_PART_ONE && frame->dlc > 0) {
			handle_mirror_part_one_locked(node, frame);
		} else if (first_byte == MULTI_CANBRIDGE_MIRROR_PART_TWO && frame->dlc > 0) {
			handle_mirror_part_two_locked(node, frame);
		} else {
			handle_reply_locked(node, frame);
		}

	} else if (extended_id && frame->id == MULTI_CANBRIDGE_UNUSED_EXTENDED_IDENTIFIER) {
		log_raw_frame_locked(frame, LOGGED_OTHER, 0, CHANNEL_UNKNOWN, false);

	} else {
		/* everything else is an external frame copied 1:1 by the mirroring node */
		mirror_frames_received++;
		log_raw_frame_locked(frame, LOGGED_MIRROR, mirror_source_node,
				     mirror_source_channel, false);
	}

	k_spin_unlock(&state_lock, key);
}

int can_bus_start(void)
{
	int ret;

	if (!device_is_ready(internal_can_device)) {
		LOG_ERR("internal CAN (TWAI) not ready");
		return -ENODEV;
	}

	ret = can_set_bitrate(internal_can_device, 1000000);
	if (ret != 0) {
		LOG_ERR("set_bitrate failed (%d)", ret);
		return ret;
	}

	ret = can_start(internal_can_device);
	if (ret != 0 && ret != -EALREADY) {
		LOG_ERR("can_start failed (%d)", ret);
		return ret;
	}

	/* accept everything: all 11-bit frames and all 29-bit frames
	 * (RTR frames too: CONFIG_CAN_ACCEPT_RTR=y, mirrored remote frames) */
	const struct can_filter all_standard = { .id = 0, .mask = 0, .flags = 0 };
	const struct can_filter all_extended = { .id = 0, .mask = 0, .flags = CAN_FILTER_IDE };

	ret = can_add_rx_filter(internal_can_device, on_frame_received, NULL, &all_standard);
	if (ret < 0) {
		LOG_ERR("standard filter failed (%d)", ret);
		return ret;
	}
	ret = can_add_rx_filter(internal_can_device, on_frame_received, NULL, &all_extended);
	if (ret < 0) {
		LOG_ERR("extended filter failed (%d)", ret);
		return ret;
	}

	LOG_INF("internal CAN up, 1 Mbit/s");
	return 0;
}

int can_bus_send_command(uint8_t opcode, uint8_t node_mask,
			 const uint8_t *arguments, uint8_t argument_count)
{
	struct can_frame frame = {0};
	int ret;

	if (argument_count > 6) {
		return -EINVAL;
	}

	frame.id = MULTI_CANBRIDGE_COMMAND_IDENTIFIER;      /* standard */
	frame.dlc = 2 + argument_count;
	frame.data[0] = opcode;
	frame.data[1] = node_mask;
	if (argument_count > 0) {
		memcpy(&frame.data[2], arguments, argument_count);
	}

	ret = can_send(internal_can_device, &frame, K_MSEC(100), NULL, NULL);

	k_spinlock_key_t key = k_spin_lock(&state_lock);
	if (ret == 0) {
		frames_sent++;
		log_raw_frame_locked(&frame, LOGGED_COMMAND, 0, CHANNEL_UNKNOWN, true);
	} else {
		frames_send_failed++;
	}
	k_spin_unlock(&state_lock, key);

	return ret;
}

static const char *can_state_name(enum can_state state)
{
	switch (state) {
	case CAN_STATE_ERROR_ACTIVE:  return "error-active";
	case CAN_STATE_ERROR_WARNING: return "error-warning";
	case CAN_STATE_ERROR_PASSIVE: return "error-passive";
	case CAN_STATE_BUS_OFF:       return "bus-off";
	case CAN_STATE_STOPPED:       return "stopped";
	default:                      return "unknown";
	}
}

static const char *const kind_names[] = { "cmd", "reply", "mirror", "other" };

int can_bus_state_json(char *buffer, size_t buffer_size)
{
	struct node_state nodes_copy[MULTI_CANBRIDGE_NODE_COUNT];
	struct logged_frame log_copy[FRAME_LOG_LENGTH];
	uint32_t log_next, received, mirrored, sent, send_failed;
	enum can_state state = CAN_STATE_STOPPED;
	struct can_bus_err_cnt error_counters = {0};
	uint32_t now = k_uptime_get_32();
	size_t used = 0;

	(void)can_get_state(internal_can_device, &state, &error_counters);

	/* take a consistent snapshot, then format outside the lock */
	k_spinlock_key_t key = k_spin_lock(&state_lock);
	memcpy(nodes_copy, nodes, sizeof(nodes));
	memcpy(log_copy, frame_log, sizeof(frame_log));
	log_next = frame_log_next;
	received = frames_received;
	mirrored = mirror_frames_received;
	sent = frames_sent;
	send_failed = frames_send_failed;
	k_spin_unlock(&state_lock, key);

#define APPEND(...)                                                              \
	do {                                                                     \
		if (used < buffer_size) {                                        \
			int written = snprintf(buffer + used, buffer_size - used,  \
					       __VA_ARGS__);                     \
			if (written > 0) {                                       \
				used += (size_t)written;                         \
			}                                                        \
		}                                                                \
	} while (0)

	struct gvret_server_statistics gvret;
	struct gs_usb_device_statistics gs_usb;

	gvret_server_get_statistics(&gvret);
	gs_usb_device_get_statistics(&gs_usb);

	APPEND("{\"state\":\"%s\",\"tec\":%u,\"rec\":%u,\"rx\":%u,\"mirror_rx\":%u,"
	       "\"tx\":%u,\"tx_failed\":%u,"
	       "\"gvret_client\":%s,\"gvret_streaming\":%s,\"gvret_sent\":%u,"
	       "\"gvret_dropped\":%u,\"usbip_attached\":%s,\"gs_started\":%s,"
	       "\"gs_bitrate\":%u,\"gs_to_host\":%u,\"gs_dropped\":%u,\"gs_discarded\":%u,"
	       "\"nodes\":[",
	       can_state_name(state), error_counters.tx_err_cnt, error_counters.rx_err_cnt,
	       received, mirrored, sent, send_failed,
	       gvret.client_connected ? "true" : "false",
	       gvret.streaming_enabled ? "true" : "false", gvret.frames_sent, gvret.frames_dropped,
	       usbip_server_attached() ? "true" : "false",
	       gs_usb.channel_started ? "true" : "false", gs_usb.bitrate,
	       gs_usb.frames_to_host, gs_usb.frames_dropped, gs_usb.host_frames_discarded);

	for (int index = 0; index < MULTI_CANBRIDGE_NODE_COUNT; index++) {
		const struct node_state *node = &nodes_copy[index];
		uint32_t age_ms = node->seen ? (now - node->last_reply_ms) : 0;

		APPEND("%s{\"id\":%d,\"seen\":%s,\"age_ms\":%u,\"opcode\":%u,\"result\":%u,"
		       "\"a2b\":%s,\"b2a\":%s,\"mirror\":%u,\"fw\":%u,"
		       "\"forwarded_a\":%u,\"forwarded_b\":%u}",
		       index ? "," : "", index + 1, node->seen ? "true" : "false", age_ms,
		       node->last_opcode, node->last_result,
		       (node->flags & MULTI_CANBRIDGE_FLAG_BRIDGE_A_TO_B) ? "true" : "false",
		       (node->flags & MULTI_CANBRIDGE_FLAG_BRIDGE_B_TO_A) ? "true" : "false",
		       (node->flags & MULTI_CANBRIDGE_FLAG_MIRROR_MASK) >> MULTI_CANBRIDGE_FLAG_MIRROR_SHIFT,
		       node->firmware_version, node->forwarded_a, node->forwarded_b);
	}

	APPEND("],\"log\":[");

	/* newest first */
	uint32_t count = MIN(log_next, (uint32_t)FRAME_LOG_LENGTH);

	for (uint32_t step = 0; step < count; step++) {
		const struct logged_frame *entry =
			&log_copy[(log_next - 1 - step) % FRAME_LOG_LENGTH];
		char data_hex[8 * 3 + 1] = "";
		size_t hex_used = 0;

		for (uint8_t byte = 0; byte < entry->data_length; byte++) {
			hex_used += snprintf(data_hex + hex_used, sizeof(data_hex) - hex_used,
					     byte ? " %02X" : "%02X", entry->data[byte]);
		}

		APPEND("%s{\"t\":%u,\"kind\":\"%s\",\"tx\":%s,\"node\":%u,\"ch\":%d,"
		       "\"id\":\"%0*X\",\"ext\":%s,\"rtr\":%s,\"dlc\":%u,\"data\":\"%s\"}",
		       step ? "," : "", entry->time_ms, kind_names[entry->kind],
		       entry->transmitted ? "true" : "false", entry->node,
		       entry->channel == CHANNEL_UNKNOWN ? -1 : entry->channel,
		       entry->extended_id ? 8 : 3, entry->identifier,
		       entry->extended_id ? "true" : "false", entry->remote ? "true" : "false",
		       entry->data_length, data_hex);
	}

	APPEND("]}");
#undef APPEND

	return (int)MIN(used, buffer_size - 1);
}
