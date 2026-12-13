/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Internal CAN bus on the ESP32-S3 (TWAI, classic CAN 1 Mbit/s).
 * Sends commands on standard ID 0x000, receives the nodes' replies (extended
 * ID 1..3) and the mirror traffic. Protocol: common/include/multi_canbridge_protocol.h.
 *
 * Identifiers are spelled out in full (project naming rule).
 */

#ifndef CAN_BUS_H_
#define CAN_BUS_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Bring up the TWAI controller, install receive filters, start receiving. */
int can_bus_start(void);

/* Send one command on standard ID 0x000:
 * data = { opcode, node_mask, arguments[0..argument_count-1] }, up to 6 arguments. */
int can_bus_send_command(uint8_t opcode, uint8_t node_mask,
			 const uint8_t *arguments, uint8_t argument_count);

/* Write the whole bus state (controller state, counters, per-node state,
 * last frames) as JSON into `buffer`. Returns the length written. */
int can_bus_state_json(char *buffer, size_t buffer_size);

#endif /* CAN_BUS_H_ */
