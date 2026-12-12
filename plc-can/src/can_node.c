/*
 * Copyright (c) 2026 Oleksii Mamontov <mamontov1@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 *
 * CAN side of the node: controller start, receive filters, NMT state, heartbeat,
 * and sending with retry. A frame is never dropped because the controller was busy:
 * it stays pending and goes out on the next pass (the CMSIS firmware lost it).
 */

#include <zephyr/kernel.h>
#include <zephyr/drivers/can.h>
#include <zephyr/sys/reboot.h>

#include "can_node.h"

static const struct device *const can_device = DEVICE_DT_GET(DT_CHOSEN(zephyr_canbus));

/* NMT, output commands and (optionally) the master heartbeat */
CAN_MSGQ_DEFINE(can_receive_queue, 16);

static uint8_t node_address;
static atomic_t node_state = ATOMIC_INIT(CAN_NODE_STATE_PRE_OPERATIONAL);
static atomic_t bus_errors;

static struct can_node_transmit_slot heartbeat_slot;
static int64_t heartbeat_next_time;

static int64_t master_last_seen_time;
static bool master_heard;

static struct can_state_change_callback bus_state_callback;

/* Called from the CAN interrupt on every controller state change */
static void can_node_bus_state_changed(const struct device *device,
				       struct can_state_change_callback *callback,
				       enum can_state state, struct can_bus_err_cnt error_counters)
{
	ARG_UNUSED(device);
	ARG_UNUSED(callback);
	ARG_UNUSED(error_counters);

	atomic_set(&bus_errors, state == CAN_STATE_ERROR_PASSIVE || state == CAN_STATE_BUS_OFF);
}

/* Called from the CAN interrupt: the mailbox is free again; an aborted frame (bus-off, stop) is sent again */
static void can_node_transmit_done(const struct device *device, int error, void *user_data)
{
	struct can_node_transmit_slot *slot = user_data;

	ARG_UNUSED(device);

	atomic_set(&slot->in_flight, 0);
	if (error != 0) {
		atomic_set(&slot->pending, 1);
	}
}

static void can_node_transmit_try(struct can_node_transmit_slot *slot)
{
	/* the previous frame of this slot is still in a mailbox: send the newest one after it */
	if (atomic_get(&slot->in_flight)) {
		atomic_set(&slot->pending, 1);
		return;
	}

	/* clear first: an abort reported after can_send() sets it again */
	atomic_set(&slot->pending, 0);
	atomic_set(&slot->in_flight, 1);

	if (can_send(can_device, &slot->frame, K_NO_WAIT, can_node_transmit_done, slot) != 0) {
		atomic_set(&slot->in_flight, 0);
		atomic_set(&slot->pending, 1);
	}
}

void can_node_transmit_request(struct can_node_transmit_slot *slot)
{
	can_node_transmit_try(slot);
}

void can_node_transmit_service(struct can_node_transmit_slot *slot)
{
	if (atomic_get(&slot->pending)) {
		can_node_transmit_try(slot);
	}
}

static void can_node_send_heartbeat_frame(enum can_node_state state)
{
	heartbeat_slot.frame.id = CANOPEN_HEARTBEAT_BASE + node_address;
	heartbeat_slot.frame.dlc = 1;
	heartbeat_slot.frame.data[0] = (uint8_t)state;
	can_node_transmit_request(&heartbeat_slot);
}

static enum can_node_state can_node_state_after_reset(void)
{
	return IS_ENABLED(CONFIG_PLC_START_OPERATIONAL) ? CAN_NODE_STATE_OPERATIONAL
							: CAN_NODE_STATE_PRE_OPERATIONAL;
}

static int can_node_add_filter(uint32_t identifier)
{
	const struct can_filter filter = {
		.id = identifier,
		.mask = CAN_STD_ID_MASK,
	};

	int filter_id = can_add_rx_filter_msgq(can_device, &can_receive_queue, &filter);

	return filter_id < 0 ? filter_id : 0;
}

int can_node_start(uint8_t address)
{
	int result;

	node_address = address;

	if (!device_is_ready(can_device)) {
		return -ENODEV;
	}

	result = can_set_bitrate(can_device, CONFIG_PLC_CAN_BITRATE);
	if (result != 0) {
		return result;
	}

	result = can_node_add_filter(CANOPEN_NMT_IDENTIFIER);
	if (result == 0) {
		result = can_node_add_filter(CANOPEN_RECEIVE_PDO1_BASE + node_address);
	}
#if CONFIG_PLC_MASTER_NODE_ADDRESS > 0
	if (result == 0) {
		result = can_node_add_filter(CANOPEN_HEARTBEAT_BASE + CONFIG_PLC_MASTER_NODE_ADDRESS);
	}
#endif
	if (result != 0) {
		return result;
	}

	can_init_state_change_callback(&bus_state_callback, can_node_bus_state_changed);
	result = can_add_state_change_callback(can_device, &bus_state_callback);
	if (result != 0) {
		return result;
	}

	result = can_start(can_device);
	if (result != 0) {
		return result;
	}

	can_node_send_heartbeat_frame(CAN_NODE_STATE_BOOT_UP);
	atomic_set(&node_state, can_node_state_after_reset());

	heartbeat_next_time = k_uptime_get() + CONFIG_PLC_HEARTBEAT_PERIOD_MS;
	master_last_seen_time = k_uptime_get();

	return 0;
}

uint8_t can_node_address(void)
{
	return node_address;
}

enum can_node_state can_node_state_get(void)
{
	return (enum can_node_state)atomic_get(&node_state);
}

bool can_node_is_operational(void)
{
	return can_node_state_get() == CAN_NODE_STATE_OPERATIONAL;
}

bool can_node_bus_has_errors(void)
{
	return atomic_get(&bus_errors) != 0;
}

int can_node_receive(struct can_frame *frame, k_timeout_t timeout)
{
	return k_msgq_get(&can_receive_queue, frame, timeout);
}

/*
 * NMT as in CiA 301: byte 0 - command specifier, byte 1 - node address (0 = all nodes).
 * Note: the CMSIS firmware of this module (and the panel) read them the other way round.
 */
bool can_node_handle_network_management(const struct can_frame *frame)
{
#if CONFIG_PLC_MASTER_NODE_ADDRESS > 0
	if (frame->id == CANOPEN_HEARTBEAT_BASE + CONFIG_PLC_MASTER_NODE_ADDRESS) {
		master_last_seen_time = k_uptime_get();
		master_heard = true;
		return true;
	}
#endif

	if (frame->id != CANOPEN_NMT_IDENTIFIER) {
		return false;
	}

	if (frame->dlc < 2) {
		return true;
	}

	uint8_t command = frame->data[0];
	uint8_t addressed_node = frame->data[1];

	if (addressed_node != 0 && addressed_node != node_address) {
		return true;
	}

	switch (command) {
	case NMT_COMMAND_START:
		atomic_set(&node_state, CAN_NODE_STATE_OPERATIONAL);
		break;
	case NMT_COMMAND_STOP:
		atomic_set(&node_state, CAN_NODE_STATE_STOPPED);
		break;
	case NMT_COMMAND_PRE_OPERATIONAL:
		atomic_set(&node_state, CAN_NODE_STATE_PRE_OPERATIONAL);
		break;
	case NMT_COMMAND_RESET_NODE:
		sys_reboot(SYS_REBOOT_COLD);
		break;
	case NMT_COMMAND_RESET_COMMUNICATION:
		can_node_send_heartbeat_frame(CAN_NODE_STATE_BOOT_UP);
		atomic_set(&node_state, can_node_state_after_reset());
		break;
	default:
		break;
	}

	return true;
}

void can_node_heartbeat_service(void)
{
	can_node_transmit_service(&heartbeat_slot);

	if (k_uptime_get() < heartbeat_next_time) {
		return;
	}

	heartbeat_next_time += CONFIG_PLC_HEARTBEAT_PERIOD_MS;
	can_node_send_heartbeat_frame(can_node_state_get());
}

bool can_node_master_lost(void)
{
#if CONFIG_PLC_MASTER_NODE_ADDRESS > 0
	/* an old panel without a heartbeat never arms the watch, so it keeps working as before */
	return master_heard && k_uptime_get() - master_last_seen_time > CONFIG_PLC_MASTER_TIMEOUT_MS;
#else
	return false;
#endif
}
