/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Internal control bus (can-internal, classic CAN 1 Mbit/s) handled by the
 * Zephyr CAN driver: receives ID 0 commands from the ESP32, sends status on the
 * node's own ID, and mirrors forwarded bridge traffic when enabled.
 */

#ifndef MB_INTERNAL_H_
#define MB_INTERNAL_H_

#include <stdbool.h>

int mb_internal_init(void);
bool mb_internal_mirror_enabled(void);

#endif /* MB_INTERNAL_H_ */
