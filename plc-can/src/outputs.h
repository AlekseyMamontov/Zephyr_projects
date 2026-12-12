/*
 * Copyright (c) 2026 Oleksii Mamontov <mamontov1@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef PLC_OUTPUTS_H_
#define PLC_OUTPUTS_H_

#include <stdint.h>
#include <zephyr/drivers/can.h>

#define OUTPUTS_COUNT 8

/* Configure the 8 output pins, all off */
int outputs_initialize(void);

/* Output command (receive PDO 1): byte 0 - values, byte 1 - mask of the outputs to change.
 * A one-byte frame changes all outputs. Mask 0 asks for the state (transmit PDO 3). */
void outputs_handle_command(const struct can_frame *frame);

/* Switch every output off (NMT stop, master lost); bus-off does not switch them off */
void outputs_switch_off_all(void);

/* Bit n = output n is on */
uint8_t outputs_current_state(void);

/* Retry of the state reply */
void outputs_service(void);

#endif /* PLC_OUTPUTS_H_ */
