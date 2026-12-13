/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Internal control bus of a bridge node (Zephyr CAN driver, 1 Mbit/s).
 * Protocol: common/include/multi_canbridge_protocol.h.
 *
 *   - receives commands on standard ID 0x000 (hardware filter: nothing else
 *     reaches this node, mirror traffic of other nodes costs no CPU here)
 *   - answers every command addressed to it with one reply on extended ID N
 *   - mirrors one external channel when asked: frames as they are, except the
 *     five reserved IDs, which are encoded on the node's own reply ID
 *
 * Identifiers are spelled out in full (project naming rule).
 */

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/can.h>
#include <zephyr/logging/log.h>

#include "mb_internal.h"
#include "mb_bridge.h"
#include "mb_node.h"
#include "multi_canbridge_protocol.h"

LOG_MODULE_REGISTER(mb_internal, LOG_LEVEL_INF);

#define FIRMWARE_VERSION 2

static const struct device *const internal_can_device =
	DEVICE_DT_GET(DT_ALIAS(can_internal));

static volatile uint32_t mirror_frames_dropped;

/* All outgoing internal-bus frames (replies and mirror) go through this queue
 * and are sent one by one by internal_transmit_thread. can_send() without a
 * callback blocks until the frame is on the wire, so the order of the queue is
 * the order on the bus — the two parts of an encoded mirror frame never swap. */
K_MSGQ_DEFINE(outgoing_queue, sizeof(struct can_frame), 64, 4);

/* Mirror traffic never takes the last few queue slots: they are kept for
 * replies, so a command is always answered even while the mirror is busy. */
#define QUEUE_SLOTS_RESERVED_FOR_REPLIES 4u

bool mb_internal_mirror_enabled(void)
{
	return mb_bridge_get_mirrored_channel() != MULTI_CANBRIDGE_MIRROR_OFF;
}

/* ---------------------------------------------------------------------------
 * Replies
 * ------------------------------------------------------------------------- */

static uint8_t current_state_flags(void)
{
	uint8_t flags = mb_bridge_get_enabled_directions() &
			(MULTI_CANBRIDGE_FLAG_BRIDGE_A_TO_B | MULTI_CANBRIDGE_FLAG_BRIDGE_B_TO_A);

	flags |= (uint8_t)(mb_bridge_get_mirrored_channel() << MULTI_CANBRIDGE_FLAG_MIRROR_SHIFT) &
		 MULTI_CANBRIDGE_FLAG_MIRROR_MASK;
	return flags;
}

/* Queue one reply. Safe in interrupt context (k_msgq_put with K_NO_WAIT). */
static void queue_reply(uint8_t opcode, uint8_t result)
{
	struct can_frame frame = {0};
	uint16_t forwarded_a = mb_bridge_forwarded_count(0);
	uint16_t forwarded_b = mb_bridge_forwarded_count(1);

	frame.id = MULTI_CANBRIDGE_REPLY_IDENTIFIER(MB_NODE_ID);
	frame.flags = CAN_FRAME_IDE;
	frame.dlc = 8;
	frame.data[0] = opcode;
	frame.data[1] = result;
	frame.data[2] = current_state_flags();
	frame.data[3] = FIRMWARE_VERSION;
	frame.data[4] = (uint8_t)forwarded_a;
	frame.data[5] = (uint8_t)(forwarded_a >> 8);
	frame.data[6] = (uint8_t)forwarded_b;
	frame.data[7] = (uint8_t)(forwarded_b >> 8);

	(void)k_msgq_put(&outgoing_queue, &frame, K_NO_WAIT);
}

/* ---------------------------------------------------------------------------
 * Mirror
 * ------------------------------------------------------------------------- */

/* Reserved ID code for part one of an encoded frame:
 * 0 = standard 0x000, 1..4 = extended 0x00000000..0x00000003. */
static uint8_t reserved_identifier_code(bool extended_id, uint32_t identifier)
{
	return extended_id ? (uint8_t)(MULTI_CANBRIDGE_MIRROR_CODE_EXTENDED_FIRST + identifier)
			   : (uint8_t)MULTI_CANBRIDGE_MIRROR_CODE_STANDARD_0X000;
}

/* Called by the bridge thread for every frame received on the mirrored channel. */
static void on_frame_received_for_mirror(uint8_t channel_index, bool extended_id, bool remote,
					 uint32_t identifier, const uint8_t *data,
					 uint8_t data_length)
{
	if (!multi_canbridge_identifier_is_reserved(extended_id, identifier)) {
		/* the normal case: copy the frame onto the internal bus as it is */
		struct can_frame frame = {0};

		frame.id = identifier;
		frame.flags = (extended_id ? CAN_FRAME_IDE : 0) | (remote ? CAN_FRAME_RTR : 0);
		frame.dlc = data_length;
		memcpy(frame.data, data, data_length);

		if (k_msgq_num_free_get(&outgoing_queue) <= QUEUE_SLOTS_RESERVED_FOR_REPLIES ||
		    k_msgq_put(&outgoing_queue, &frame, K_NO_WAIT) != 0) {
			mirror_frames_dropped++;
		}
		return;
	}

	/* A reserved ID (standard 0x000 or extended 0..3) would look like our own
	 * command or reply, so it is encoded on this node's reply ID. */
	struct can_frame part_one = {0};
	struct can_frame part_two = {0};
	uint8_t bytes_in_part_one = MIN(data_length, 6u);
	bool needs_part_two = data_length > 6u;

	part_one.id = MULTI_CANBRIDGE_REPLY_IDENTIFIER(MB_NODE_ID);
	part_one.flags = CAN_FRAME_IDE;
	part_one.dlc = 2u + bytes_in_part_one;
	part_one.data[0] = MULTI_CANBRIDGE_MIRROR_PART_ONE | (channel_index & 1u);
	part_one.data[1] = (uint8_t)(reserved_identifier_code(extended_id, identifier)
				     << MULTI_CANBRIDGE_MIRROR_CODE_SHIFT) |
			   (remote ? MULTI_CANBRIDGE_MIRROR_REMOTE_BIT : 0u) |
			   (data_length & MULTI_CANBRIDGE_MIRROR_LENGTH_MASK);
	memcpy(&part_one.data[2], data, bytes_in_part_one);

	if (needs_part_two) {
		part_two.id = MULTI_CANBRIDGE_REPLY_IDENTIFIER(MB_NODE_ID);
		part_two.flags = CAN_FRAME_IDE;
		part_two.dlc = 1u + (data_length - 6u);
		part_two.data[0] = MULTI_CANBRIDGE_MIRROR_PART_TWO;
		memcpy(&part_two.data[1], &data[6], data_length - 6u);
	}

	/* both parts or nothing: a lonely part one would leave the ESP32 waiting.
	 * Only this thread puts mirror frames; a reply from the RX interrupt may
	 * take a slot between the check and the puts, but it only uses the
	 * reserved slots, so both parts still fit. */
	uint32_t frames_needed = needs_part_two ? 2u : 1u;

	if (k_msgq_num_free_get(&outgoing_queue) < frames_needed + QUEUE_SLOTS_RESERVED_FOR_REPLIES) {
		mirror_frames_dropped++;
		return;
	}
	(void)k_msgq_put(&outgoing_queue, &part_one, K_NO_WAIT);
	if (needs_part_two && k_msgq_put(&outgoing_queue, &part_two, K_NO_WAIT) != 0) {
		mirror_frames_dropped++;
	}
}

/* ---------------------------------------------------------------------------
 * Commands (standard ID 0x000). Runs in the CAN driver's receive interrupt.
 * ------------------------------------------------------------------------- */

static void on_command_frame(const struct device *device, struct can_frame *frame, void *user)
{
	ARG_UNUSED(device);
	ARG_UNUSED(user);

	if (frame->dlc < 2) {
		return;                     /* not a valid command */
	}

	uint8_t opcode = frame->data[0];
	uint8_t node_mask = frame->data[1];

	if ((node_mask & MULTI_CANBRIDGE_NODE_MASK(MB_NODE_ID)) == 0) {
		return;                     /* not addressed to this node: stay silent */
	}

	uint8_t result = MULTI_CANBRIDGE_RESULT_OK;

	switch (opcode) {
	case MULTI_CANBRIDGE_OPCODE_BRIDGE:
		if (frame->dlc >= 3) {
			mb_bridge_set_enabled_directions(frame->data[2]);
		} else {
			result = MULTI_CANBRIDGE_RESULT_BAD_ARGUMENT;
		}
		break;

	case MULTI_CANBRIDGE_OPCODE_MIRROR:
		if (frame->dlc >= 3 && frame->data[2] <= MULTI_CANBRIDGE_MIRROR_CHANNEL_B) {
			mb_bridge_set_mirrored_channel(frame->data[2]);
		} else {
			result = MULTI_CANBRIDGE_RESULT_BAD_ARGUMENT;
		}
		break;

	case MULTI_CANBRIDGE_OPCODE_PING:
		break;                      /* nothing to change, just answer */

	default:
		result = MULTI_CANBRIDGE_RESULT_UNKNOWN_COMMAND;
		break;
	}

	queue_reply(opcode, result);    /* state AFTER the command */
}

/* ---------------------------------------------------------------------------
 * Transmit thread and init
 * ------------------------------------------------------------------------- */

static void internal_transmit_thread(void *arg1, void *arg2, void *arg3)
{
	ARG_UNUSED(arg1); ARG_UNUSED(arg2); ARG_UNUSED(arg3);
	struct can_frame frame;

	for (;;) {
		if (k_msgq_get(&outgoing_queue, &frame, K_FOREVER) == 0) {
			/* no callback: blocks until sent, keeps the queue order */
			(void)can_send(internal_can_device, &frame, K_MSEC(5), NULL, NULL);
		}
	}
}

K_THREAD_DEFINE(internal_transmit_tid, 1024, internal_transmit_thread, NULL, NULL, NULL,
		6, 0, 0);

int mb_internal_init(void)
{
	int ret;

	if (!device_is_ready(internal_can_device)) {
		LOG_ERR("internal CAN device not ready");
		return -ENODEV;
	}

	ret = can_set_bitrate(internal_can_device, 1000000);
	if (ret != 0) {
		LOG_ERR("set_bitrate: %d", ret);
		return ret;
	}

	ret = can_start(internal_can_device);
	if (ret != 0 && ret != -EALREADY) {
		LOG_ERR("can_start: %d", ret);
		return ret;
	}

	/* only standard ID 0x000 (data frames) reaches this node */
	const struct can_filter command_filter = {
		.id = MULTI_CANBRIDGE_COMMAND_IDENTIFIER,
		.mask = CAN_STD_ID_MASK,
		.flags = 0,
	};

	ret = can_add_rx_filter(internal_can_device, on_command_frame, NULL, &command_filter);
	if (ret < 0) {
		LOG_ERR("add_rx_filter: %d", ret);
		return ret;
	}

	mb_bridge_set_mirror_callback(on_frame_received_for_mirror);

	/* one single message after power-up so the ESP32 sees that this node
	 * (re)started; after that the node only answers commands */
	queue_reply(MULTI_CANBRIDGE_OPCODE_STARTED, MULTI_CANBRIDGE_RESULT_OK);

	LOG_INF("internal bus up, node %d", MB_NODE_ID);
	return 0;
}
