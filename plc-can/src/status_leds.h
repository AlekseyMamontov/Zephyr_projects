/*
 * Copyright (c) 2026 Oleksii Mamontov <mamontov1@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef PLC_STATUS_LEDS_H_
#define PLC_STATUS_LEDS_H_

#include <stdbool.h>

int status_leds_initialize(void);

/*
 * STATUS: operational - blinks 1 Hz, pre-operational - blinks 4 Hz, stopped - on.
 * ERROR:  on - CAN bus errors (error-passive / bus-off) or master lost,
 *         blinks 1 Hz - a thermocouple is open, off - no faults.
 */
void status_leds_service(bool bus_or_master_fault, bool thermocouple_fault);

#endif /* PLC_STATUS_LEDS_H_ */
