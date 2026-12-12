/*
 * Copyright (c) 2026 Oleksii Mamontov <mamontov1@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef PLC_NODE_ADDRESS_H_
#define PLC_NODE_ADDRESS_H_

#include <stdint.h>

/* Read the DIP switch SW1 through the 74HC165 and return the CANopen node address (1..127).
 * An all-zero switch gives CONFIG_PLC_NODE_ADDRESS_DEFAULT. */
uint8_t node_address_read_from_switch(void);

#endif /* PLC_NODE_ADDRESS_H_ */
