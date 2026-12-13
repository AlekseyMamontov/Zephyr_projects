/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Register-level CAN bridge between the two external FDCAN channels
 * (can-ext-a / can-ext-b). Classic CAN. The hot path polls RX FIFO0 and copies
 * each frame into the peer's TX FIFO, applying the substitution table on the way
 * (see mb_subst.h). Timing and message-RAM layout mirror the user's car-tested
 * STM32G473 CMSIS bridge.
 *
 * Naming rule for this project: identifiers are spelled out in full, no cryptic
 * abbreviations, so the code reads like prose.
 */

#ifndef MB_BRIDGE_H_
#define MB_BRIDGE_H_

#include <stdint.h>
#include <stdbool.h>

/* Which forwarding directions are enabled (bit mask). */
#define MB_BRIDGE_ENABLE_A_TO_B (1u << 0)
#define MB_BRIDGE_ENABLE_B_TO_A (1u << 1)

/* Called for every frame RECEIVED on the mirrored channel, exactly as it came
 * from the bus (before substitution), at the moment it leaves RX FIFO0 — so a
 * frame held back by back-pressure is mirrored once, not on every retry.
 * channel_index: 0 = channel A, 1 = channel B. Runs in the bridge polling thread. */
typedef void (*mb_bridge_mirror_callback_t)(uint8_t channel_index,
					    bool extended_id,
					    bool remote,
					    uint32_t identifier,
					    const uint8_t *data,
					    uint8_t data_length);

void mb_bridge_init(void);

void mb_bridge_set_enabled_directions(uint8_t direction_mask);
uint8_t mb_bridge_get_enabled_directions(void);

void mb_bridge_set_mirror_callback(mb_bridge_mirror_callback_t callback);

/* Which external channel is mirrored: 0 = none, 1 = channel A, 2 = channel B
 * (same values as enum multi_canbridge_mirror_channel in multi_canbridge_protocol.h). */
void mb_bridge_set_mirrored_channel(uint8_t mirrored_channel);
uint8_t mb_bridge_get_mirrored_channel(void);

/* Do one polling pass over both directions; returns how many frames were
 * forwarded in this pass (0 when both RX FIFOs were empty). */
uint32_t mb_bridge_forward_pending(void);

/* Count of frames forwarded out of the given channel (low 16 bits, wraps).
 * channel_index: 0 = channel A, 1 = channel B. */
uint16_t mb_bridge_forwarded_count(uint8_t channel_index);

#endif /* MB_BRIDGE_H_ */
