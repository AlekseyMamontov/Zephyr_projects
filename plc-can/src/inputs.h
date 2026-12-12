/*
 * Copyright (c) 2026 Oleksii Mamontov <mamontov1@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef PLC_INPUTS_H_
#define PLC_INPUTS_H_

#include <stdint.h>

/*
 * Input byte of transmit PDO 1, the same layout as the CMSIS firmware (the panel depends on it).
 * Every bit is the pin level: 1 - contact open, 0 - contact closed.
 *   bit 0..4 - inputs 1..5 (PA8..PA12)
 *   bit 5    - always 0
 *   bit 6    - mains detector: 0 - 220 V present, 1 - absent (new, was always 0)
 *   bit 7    - input 6 (PA15)
 */
#define INPUTS_BIT_MAINS 6

/* Read the current pin levels; the gpio-keys driver reports only changes after this */
int inputs_initialize(void);

/* Send on change at once, the full state every CONFIG_PLC_INPUTS_PERIOD_MS, retry when busy */
void inputs_service(void);

uint8_t inputs_frame_byte(void);

#endif /* PLC_INPUTS_H_ */
