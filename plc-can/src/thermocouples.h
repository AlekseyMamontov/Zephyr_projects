/*
 * Copyright (c) 2026 Oleksii Mamontov <mamontov1@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef PLC_THERMOCOUPLES_H_
#define PLC_THERMOCOUPLES_H_

#include <stdbool.h>
#include <stdint.h>

/* Sent instead of a temperature when the thermocouple is open or cannot be read.
 * Anything above 999 is shown as a fault by the panel. */
#define THERMOCOUPLE_TEMPERATURE_FAULT 0xFFFF

/* Read both MAX6675 every CONFIG_PLC_TEMPERATURE_PERIOD_MS and send transmit PDO 2:
 * bytes 0..1 - temperature 1, bytes 2..3 - temperature 2, whole degrees C, little endian. */
void thermocouples_service(void);

/* true while at least one thermocouple is open or unreadable */
bool thermocouples_have_fault(void);

#endif /* PLC_THERMOCOUPLES_H_ */
