/*
 * Copyright (c) 2026 Oleksii Mamontov <mamontov1@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef PLC_CAN_NODE_H_
#define PLC_CAN_NODE_H_

#include <stdbool.h>
#include <stdint.h>
#include <zephyr/kernel.h>
#include <zephyr/drivers/can.h>

/* CANopen function codes (frame identifier = function code + node address) */
#define CANOPEN_NMT_IDENTIFIER          0x000
#define CANOPEN_TRANSMIT_PDO1_BASE      0x180   /* inputs */
#define CANOPEN_RECEIVE_PDO1_BASE       0x200   /* output command */
#define CANOPEN_TRANSMIT_PDO2_BASE      0x280   /* temperatures */
#define CANOPEN_TRANSMIT_PDO3_BASE      0x380   /* output state on request */
#define CANOPEN_HEARTBEAT_BASE          0x700

/* NMT commands */
#define NMT_COMMAND_START               0x01
#define NMT_COMMAND_STOP                0x02
#define NMT_COMMAND_PRE_OPERATIONAL     0x80
#define NMT_COMMAND_RESET_NODE          0x81
#define NMT_COMMAND_RESET_COMMUNICATION 0x82

/* NMT states as sent in the heartbeat */
enum can_node_state {
	CAN_NODE_STATE_BOOT_UP = 0x00,
	CAN_NODE_STATE_STOPPED = 0x04,
	CAN_NODE_STATE_OPERATIONAL = 0x05,
	CAN_NODE_STATE_PRE_OPERATIONAL = 0x7F,
};

/* A frame that must reach the bus: if the controller is busy or the frame is aborted
 * (bus-off), `pending` stays set and the frame is sent again on the next pass.
 * Only one frame of a slot is in a mailbox at a time (`in_flight`): the driver sends frames with the
 * same identifier in mailbox order, not in request order, so a newer state could be overtaken by an older one. */
struct can_node_transmit_slot {
	struct can_frame frame;
	atomic_t pending;
	atomic_t in_flight;
};

/* Configure the controller, the receive filters and start it. Sends the boot-up message. */
int can_node_start(uint8_t node_address);

uint8_t can_node_address(void);
enum can_node_state can_node_state_get(void);
bool can_node_is_operational(void);

/* Bus state for the error LED: true while error-passive or bus-off */
bool can_node_bus_has_errors(void);

/* Wait up to `timeout` for a received frame; returns 0 and fills `frame` when one arrived */
int can_node_receive(struct can_frame *frame, k_timeout_t timeout);

/* Handle NMT; returns true if the frame was an NMT frame */
bool can_node_handle_network_management(const struct can_frame *frame);

/* Mark the slot pending and try to queue it now; a busy controller leaves it pending */
void can_node_transmit_request(struct can_node_transmit_slot *slot);

/* Retry every pending slot (call on each pass of the main loop) */
void can_node_transmit_service(struct can_node_transmit_slot *slot);

/* Periodic heartbeat with the NMT state */
void can_node_heartbeat_service(void);

/* Master heartbeat watch (CiA 301 heartbeat consumer): starts with the first heartbeat of the master,
 * then true while the master has been silent longer than CONFIG_PLC_MASTER_TIMEOUT_MS.
 * Always false when CONFIG_PLC_MASTER_NODE_ADDRESS is 0 or the master never sent a heartbeat. */
bool can_node_master_lost(void);

#endif /* PLC_CAN_NODE_H_ */
