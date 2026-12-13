/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * MULTI CANBRIDGE internal-bus protocol (classic CAN, 1 Mbit/s).
 * Shared between the STM32 bridge nodes (MCU1..MCU3) and the ESP32-S3.
 *
 * Identifiers are spelled out in full (project naming rule).
 *
 * ---------------------------------------------------------------------------
 * Reserved identifiers (everything else on the internal bus is mirror traffic)
 * ---------------------------------------------------------------------------
 *
 *   standard 0x000          command, ESP32 -> nodes          (highest priority)
 *   extended 0x00000000     never used, kept free so no mirrored frame can
 *                           overtake the replies
 *   extended 0x00000001..3  reply / message from MCU1..MCU3   (second priority)
 *
 * Arbitration order on the bus: standard 0x000 wins against everything; the
 * extended IDs 1..3 have base ID 0, so they win against every standard ID from
 * 0x001 up and every larger extended ID. Mirror traffic therefore never delays
 * a command or a reply.
 *
 * ---------------------------------------------------------------------------
 * Command (standard 0x000, DLC 2..8)
 * ---------------------------------------------------------------------------
 *   data[0] = opcode (MULTI_CANBRIDGE_OPCODE_*)
 *   data[1] = node mask: bit0 = MCU1, bit1 = MCU2, bit2 = MCU3
 *   data[2..] = arguments of the opcode
 *
 * Every node named in the mask answers with exactly one reply. A node never
 * talks by itself, except one MULTI_CANBRIDGE_OPCODE_STARTED reply after power-up.
 *
 * ---------------------------------------------------------------------------
 * Reply (extended 0x0000000N from node N, DLC 8)
 * ---------------------------------------------------------------------------
 *   data[0] = opcode being answered (MULTI_CANBRIDGE_OPCODE_*), never in 0xE0..0xEF
 *   data[1] = result (MULTI_CANBRIDGE_RESULT_*)
 *   data[2] = state flags (MULTI_CANBRIDGE_FLAG_*), state AFTER the command
 *   data[3] = firmware version
 *   data[4..5] = frames forwarded out of channel A, low 16 bits, little endian
 *   data[6..7] = frames forwarded out of channel B, low 16 bits, little endian
 *
 * ---------------------------------------------------------------------------
 * Mirror
 * ---------------------------------------------------------------------------
 * One node mirrors one of its external channels at a time (the ESP32 makes
 * sure of that). Every frame RECEIVED on that channel is copied onto the
 * internal bus exactly as it is: same ID, same IDE/RTR flags, same DLC and
 * data, one frame. 11-bit and 29-bit frames are both lossless.
 *
 * Only an external frame whose ID is one of the five reserved ones (standard
 * 0x000, extended 0x00000000..0x00000003) cannot be copied as it is. Such a
 * frame is sent on the mirroring node's own reply ID, marked by data[0]:
 *
 *   part one (always):
 *     data[0]    = MULTI_CANBRIDGE_MIRROR_PART_ONE | channel (0 = A, 1 = B)
 *     data[1]    = [reserved ID code : 7..5][RTR : 4][DLC : 3..0]
 *     data[2..7] = data bytes 0..5 of the external frame (as many as it has)
 *     DLC        = 2 + min(external DLC, 6)
 *   part two (only when the external frame has 7 or 8 data bytes):
 *     data[0]    = MULTI_CANBRIDGE_MIRROR_PART_TWO
 *     data[1..2] = data bytes 6..7
 *     DLC        = 1 + (external DLC - 6)
 *
 * A reply and a mirror part are told apart by data[0]: opcodes never use the
 * range 0xE0..0xEF.
 */

#ifndef MULTI_CANBRIDGE_PROTOCOL_H_
#define MULTI_CANBRIDGE_PROTOCOL_H_

#include <stdbool.h>
#include <stdint.h>

/* ---- identifiers ---- */
#define MULTI_CANBRIDGE_COMMAND_IDENTIFIER             0x000u  /* standard */
#define MULTI_CANBRIDGE_REPLY_IDENTIFIER(node)         ((uint32_t)(node))  /* extended, node 1..3 */
#define MULTI_CANBRIDGE_UNUSED_EXTENDED_IDENTIFIER     0x00000000u

#define MULTI_CANBRIDGE_NODE_COUNT                     3
#define MULTI_CANBRIDGE_NODE_MASK(node)                (1u << ((node) - 1))  /* node 1..3 */
#define MULTI_CANBRIDGE_ALL_NODES_MASK                 0x07u

/* ---- opcodes (command data[0], reply data[0]) ---- */
enum multi_canbridge_opcode {
	/* reply only: node has just powered up */
	MULTI_CANBRIDGE_OPCODE_STARTED = 0x00,
	/* data[2] = direction mask (MULTI_CANBRIDGE_FLAG_BRIDGE_*) */
	MULTI_CANBRIDGE_OPCODE_BRIDGE  = 0x01,
	/* data[2] = MULTI_CANBRIDGE_MIRROR_OFF / _CHANNEL_A / _CHANNEL_B */
	MULTI_CANBRIDGE_OPCODE_MIRROR  = 0x02,
	/* no arguments: just answer with the state */
	MULTI_CANBRIDGE_OPCODE_PING    = 0x03,
	/* 0x10..0x12 reserved for the table transfer (next stage) */
};

/* ---- reply data[1] ---- */
enum multi_canbridge_result {
	MULTI_CANBRIDGE_RESULT_OK              = 0,
	/* 1..3 reserved for the table transfer (CRC, frame count, timeout) */
	MULTI_CANBRIDGE_RESULT_UNKNOWN_COMMAND = 4,
	MULTI_CANBRIDGE_RESULT_BAD_ARGUMENT    = 5,
};

/* ---- reply data[2]: state flags ---- */
#define MULTI_CANBRIDGE_FLAG_BRIDGE_A_TO_B             (1u << 0)
#define MULTI_CANBRIDGE_FLAG_BRIDGE_B_TO_A             (1u << 1)
#define MULTI_CANBRIDGE_FLAG_MIRROR_SHIFT              2  /* bits 3..2 = mirrored channel */
#define MULTI_CANBRIDGE_FLAG_MIRROR_MASK               (3u << MULTI_CANBRIDGE_FLAG_MIRROR_SHIFT)

/* ---- MULTI_CANBRIDGE_OPCODE_MIRROR argument ---- */
enum multi_canbridge_mirror_channel {
	MULTI_CANBRIDGE_MIRROR_OFF       = 0,
	MULTI_CANBRIDGE_MIRROR_CHANNEL_A = 1,
	MULTI_CANBRIDGE_MIRROR_CHANNEL_B = 2,
};

/* ---- encoded mirror frames (reserved external IDs) ---- */
#define MULTI_CANBRIDGE_MIRROR_PART_ONE                0xE0u  /* | channel bit (0 = A, 1 = B) */
#define MULTI_CANBRIDGE_MIRROR_PART_TWO                0xE8u
#define MULTI_CANBRIDGE_MIRROR_MARKER_FIRST            0xE0u  /* opcodes never use 0xE0..0xEF */
#define MULTI_CANBRIDGE_MIRROR_MARKER_LAST             0xEFu

/* part one, data[1]: [reserved ID code : 7..5][RTR : 4][DLC : 3..0]
 * reserved ID code 0 = standard 0x000, 1..4 = extended 0x00000000..0x00000003 */
#define MULTI_CANBRIDGE_MIRROR_CODE_SHIFT              5
#define MULTI_CANBRIDGE_MIRROR_REMOTE_BIT              (1u << 4)
#define MULTI_CANBRIDGE_MIRROR_LENGTH_MASK             0x0Fu
#define MULTI_CANBRIDGE_MIRROR_CODE_STANDARD_0X000     0u
#define MULTI_CANBRIDGE_MIRROR_CODE_EXTENDED_FIRST     1u  /* + extended ID (0..3) */

/* Is this external frame's ID one of the five reserved ones? */
static inline bool multi_canbridge_identifier_is_reserved(bool extended_id, uint32_t identifier)
{
	return extended_id ? (identifier <= 3u) : (identifier == MULTI_CANBRIDGE_COMMAND_IDENTIFIER);
}

#endif /* MULTI_CANBRIDGE_PROTOCOL_H_ */
