/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Identifiers are spelled out in full (project naming rule).
 */

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/pinctrl.h>
#include <soc.h>

#include "mb_bridge.h"
#include "mb_subst.h"

/* The two external FDCAN channels are "disabled" in the board overlay so Zephyr
 * does not claim them; we own them at register level. Their pins are still
 * described in the devicetree, so we fetch each node's pin configuration here and
 * apply it ourselves (Zephyr does not configure pins for a disabled node). */
PINCTRL_DT_DEFINE(DT_ALIAS(can_ext_a));
PINCTRL_DT_DEFINE(DT_ALIAS(can_ext_b));
static const struct pinctrl_dev_config *const pinctrl_ext_a =
	PINCTRL_DT_DEV_CONFIG_GET(DT_ALIAS(can_ext_a));
static const struct pinctrl_dev_config *const pinctrl_ext_b =
	PINCTRL_DT_DEV_CONFIG_GET(DT_ALIAS(can_ext_b));

/* ---- STM32G4 fixed message-RAM layout (per FDCAN instance, 0x350 bytes) ----
 * Unlike the generic Bosch M_CAN, the G4 FDCAN has FIXED section offsets and a
 * fixed 72-byte (18-word) element size; there is no RXF0C/TXBC/RXESC address
 * configuration. These constants match the user's proven STM32G473 bridge. */
#define CAN_ELEMENT_BYTES            72u     /* 2 header words + 16 data words  */
#define CAN_RX_FIFO0_OFFSET          0x00B0u /* RX FIFO0, 3 elements            */
#define CAN_TX_BUFFERS_OFFSET        0x0278u /* TX buffers, 3 elements          */
#define CAN_MESSAGE_RAM_PER_INSTANCE 0x350u  /* message-RAM slice per instance  */

/* 500 kbit/s at the 80 MHz FDCAN kernel clock (PLL-Q), sample point 85%.
 * Exactly the values from the user's proven STM32G473 bridge. */
#define CAN_BIT_TIMING_500K (                                  \
	(1u  << FDCAN_NBTP_NSJW_Pos)   |                       \
	(1u  << FDCAN_NBTP_NBRP_Pos)   |                       \
	(66u << FDCAN_NBTP_NTSEG1_Pos) |                       \
	(11u << FDCAN_NBTP_NTSEG2_Pos))

struct can_channel {
	FDCAN_GlobalTypeDef *registers;     /* FDCAN control registers           */
	uint32_t message_ram_base;          /* this instance's message-RAM slice */
	volatile uint16_t forwarded_count;  /* frames forwarded out of this chan */
};

static struct can_channel channel_a;
static struct can_channel channel_b;
static uint8_t enabled_directions = MB_BRIDGE_ENABLE_A_TO_B | MB_BRIDGE_ENABLE_B_TO_A;
static mb_bridge_mirror_callback_t mirror_callback;
static volatile uint8_t mirrored_channel;   /* 0 = none, 1 = A, 2 = B */

/* The polling thread starts at kernel boot, before main() calls mb_bridge_init().
 * Until init has run, channel registers are NULL, so the hot path must not touch
 * them. This flag gates it. */
static volatile bool bridge_initialized;

/* Message-RAM base for an FDCAN instance, from its control-register address.
 * FDCAN1/2/3 control blocks are 0x400 apart; their RAM slices are 0x350 apart. */
static uint32_t fdcan_message_ram_base(uint32_t control_register_base)
{
	uint32_t instance_index = (control_register_base - FDCAN1_BASE) / 0x400u; /* 0,1,2 */
	return SRAMCAN_BASE + instance_index * CAN_MESSAGE_RAM_PER_INSTANCE;
}

/* Spin until (register & bit_mask) matches `want_set`, but never forever: give
 * up after a bounded number of reads. Returns true on success, false on timeout.
 * A timeout means the peripheral did not respond (e.g. its clock is off) — we
 * then skip this channel instead of hanging the whole firmware. */
static bool wait_for_bit(volatile uint32_t *reg, uint32_t bit_mask, bool want_set)
{
	for (uint32_t tries = 0; tries < 1000000u; tries++) {
		bool is_set = (*reg & bit_mask) != 0u;
		if (is_set == want_set) {
			return true;
		}
	}
	return false;
}

static bool can_channel_init(struct can_channel *channel, uint32_t control_register_base,
			     const struct pinctrl_dev_config *pins)
{
	channel->registers = (FDCAN_GlobalTypeDef *)control_register_base;
	channel->message_ram_base = fdcan_message_ram_base(control_register_base);
	channel->forwarded_count = 0;

	FDCAN_GlobalTypeDef *can = channel->registers;

	/* Make sure the FDCAN peripheral clock is on. On STM32G4 a single enable
	 * bit feeds all three FDCAN instances; the kernel-clock source (PLL-Q) is
	 * selected by Zephyr for the internal channel and shared. We enable the bus
	 * clock ourselves so this does not depend on Zephyr's init order. */
	RCC->APB1ENR1 |= RCC_APB1ENR1_FDCANEN;
	(void)RCC->APB1ENR1;   /* read back: let the clock enable take effect */

	/* Configure this channel's RX/TX pins (the node is disabled, so Zephyr did
	 * not do it). */
	(void)pinctrl_apply_state(pins, PINCTRL_STATE_DEFAULT);

	/* enter initialization mode and unlock the configuration registers */
	can->CCCR |= FDCAN_CCCR_INIT;
	if (!wait_for_bit(&can->CCCR, FDCAN_CCCR_INIT, true)) {
		return false;   /* controller not responding — skip this channel */
	}
	can->CCCR |= FDCAN_CCCR_CCE;

	/* this bridge polls: no interrupts */
	can->IE = 0;
	can->ILE = 0;

	/* clear this instance's message RAM (212 words) */
	volatile uint32_t *message_ram = (volatile uint32_t *)channel->message_ram_base;
	for (uint32_t word = 0; word < CAN_MESSAGE_RAM_PER_INSTANCE / 4u; word++) {
		message_ram[word] = 0;
	}

	can->NBTP = CAN_BIT_TIMING_500K;
	can->RXGFC = 0;   /* no filters: accept every frame into RX FIFO0 */
	can->TXBC  = 0;   /* TX FIFO mode (G4: 3 TX buffers, fixed size)  */

	/* classic CAN: no flexible data rate, no bit-rate switching */
	can->CCCR &= ~(FDCAN_CCCR_FDOE | FDCAN_CCCR_BRSE);

	/* leave initialization mode -> normal operation */
	can->CCCR &= ~(FDCAN_CCCR_INIT | FDCAN_CCCR_CCE);
	(void)wait_for_bit(&can->CCCR, FDCAN_CCCR_INIT, false);
	return true;
}

void mb_bridge_init(void)
{
	can_channel_init(&channel_a, DT_REG_ADDR(DT_ALIAS(can_ext_a)), pinctrl_ext_a);
	can_channel_init(&channel_b, DT_REG_ADDR(DT_ALIAS(can_ext_b)), pinctrl_ext_b);
	bridge_initialized = true;
}

void mb_bridge_set_enabled_directions(uint8_t direction_mask)
{
	enabled_directions = direction_mask &
			     (MB_BRIDGE_ENABLE_A_TO_B | MB_BRIDGE_ENABLE_B_TO_A);
}

uint8_t mb_bridge_get_enabled_directions(void)
{
	return enabled_directions;
}

void mb_bridge_set_mirror_callback(mb_bridge_mirror_callback_t callback)
{
	mirror_callback = callback;
}

void mb_bridge_set_mirrored_channel(uint8_t channel)
{
	mirrored_channel = (channel <= 2u) ? channel : 0u;
}

uint8_t mb_bridge_get_mirrored_channel(void)
{
	return mirrored_channel;
}

uint16_t mb_bridge_forwarded_count(uint8_t channel_index)
{
	return (channel_index == 0) ? channel_a.forwarded_count
				    : channel_b.forwarded_count;
}

/* One frame as it sits in RX FIFO0, decoded from the message-RAM element. */
struct received_frame {
	uint32_t fifo_index;      /* RX FIFO0 get index, needed to release it   */
	uint32_t header_word0;    /* ESI, XTD, RTR, identifier                  */
	uint32_t header_word1;    /* data length code, etc.                     */
	bool extended_id;
	bool remote;
	uint32_t identifier;
	uint8_t length_code;      /* DLC as on the wire (classic: 9..15 = 8)    */
	uint8_t data_length;      /* real number of data bytes, 0..8            */
	uint8_t data[8];
};

/* Read the oldest frame of RX FIFO0 without releasing it.
 * Returns false when the FIFO is empty. */
static bool can_channel_peek_received(struct can_channel *channel,
				      struct received_frame *frame)
{
	FDCAN_GlobalTypeDef *can = channel->registers;

	if (!(can->RXF0S & FDCAN_RXF0S_F0FL)) {
		return false;
	}

	frame->fifo_index = (can->RXF0S & FDCAN_RXF0S_F0GI) >> FDCAN_RXF0S_F0GI_Pos;

	volatile uint32_t *element = (volatile uint32_t *)
		(channel->message_ram_base + CAN_RX_FIFO0_OFFSET +
		 frame->fifo_index * CAN_ELEMENT_BYTES);

	frame->header_word0 = element[0];
	frame->header_word1 = element[1];
	uint32_t data_low  = element[2];   /* data bytes 0..3 */
	uint32_t data_high = element[3];   /* data bytes 4..7 */

	frame->extended_id = (frame->header_word0 & (1u << 30)) != 0u;   /* XTD */
	frame->remote      = (frame->header_word0 & (1u << 29)) != 0u;   /* RTR */
	frame->identifier  = frame->extended_id ? (frame->header_word0 & 0x1FFFFFFFu)
						: ((frame->header_word0 >> 18) & 0x7FFu);
	frame->length_code = (uint8_t)((frame->header_word1 >> 16) & 0xFu);
	frame->data_length = MIN(frame->length_code, 8u);

	for (uint8_t byte = 0; byte < 4; byte++) {
		frame->data[byte]     = (uint8_t)(data_low  >> (8u * byte));
		frame->data[byte + 4] = (uint8_t)(data_high >> (8u * byte));
	}
	return true;
}

/* Release the frame from RX FIFO0. This is the single place where a received
 * frame leaves the channel (forwarded, dropped by the table or discarded), so
 * the mirror copy is taken here: exactly once per received frame. */
static void can_channel_release_received(struct can_channel *channel,
					 const struct received_frame *frame,
					 uint8_t channel_index)
{
	if (mirror_callback != NULL && mirrored_channel == channel_index + 1u) {
		mirror_callback(channel_index, frame->extended_id, frame->remote,
				frame->identifier, frame->data, frame->data_length);
	}
	channel->registers->RXF0A = frame->fifo_index;
}

/* Forward one frame from `source` to `destination` if one is waiting.
 * Returns 1 if a frame was forwarded, 0 otherwise. */
static uint32_t bridge_forward_one_frame(struct can_channel *source,
					 struct can_channel *destination,
					 uint8_t source_channel_index,
					 enum mb_dir direction)
{
	struct received_frame frame;

	if (!can_channel_peek_received(source, &frame)) {
		return 0;
	}

	/* If the destination TX FIFO is full, leave the RX element in place and
	 * retry on the next pass (back-pressure, as in the proven bridge). */
	if (destination->registers->TXFQS & FDCAN_TXFQS_TFQF) {
		return 0;
	}

	/* work on a copy: the mirror must see the frame as it came from the bus */
	uint32_t identifier = frame.identifier;
	uint8_t data[8];

	memcpy(data, frame.data, sizeof(data));

	/* apply the substitution table (empty table = leave everything unchanged) */
	struct mb_subst_result result =
		mb_subst_apply(direction, &identifier, data, frame.data_length);

	if (result.drop) {
		can_channel_release_received(source, &frame, source_channel_index);
		return 0;
	}

	uint32_t tx_put_index =
		(destination->registers->TXFQS & FDCAN_TXFQS_TFQPI) >> FDCAN_TXFQS_TFQPI_Pos;
	volatile uint32_t *tx_element = (volatile uint32_t *)
		(destination->message_ram_base + CAN_TX_BUFFERS_OFFSET +
		 tx_put_index * CAN_ELEMENT_BYTES);

	/* rebuild the header: keep XTD (bit 30) and RTR (bit 29), set the id */
	uint32_t tx_header_word0 = frame.header_word0 & (3u << 29);
	if (frame.extended_id) {
		tx_header_word0 |= (identifier & 0x1FFFFFFFu);
	} else {
		tx_header_word0 |= (identifier & 0x7FFu) << 18;
	}

	tx_element[0] = tx_header_word0 & 0x7FFFFFFFu;               /* clear ESI */
	tx_element[1] = (uint32_t)frame.length_code << 16;           /* classic: no FDF/BRS */
	tx_element[2] = (uint32_t)data[0] | ((uint32_t)data[1] << 8) |
			((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 24);
	tx_element[3] = (uint32_t)data[4] | ((uint32_t)data[5] << 8) |
			((uint32_t)data[6] << 16) | ((uint32_t)data[7] << 24);

	destination->registers->TXBAR = (1u << tx_put_index);   /* request transmit */

	can_channel_release_received(source, &frame, source_channel_index);
	source->forwarded_count++;
	return 1;
}

/* Bus-off: the FDCAN sets INIT by itself and stops taking part in the bus.
 * Clearing INIT starts the standard recovery (the controller waits for
 * 128 x 11 recessive bits, then rejoins the bus). Without this the channel
 * would stay dead until reboot. */
static void can_channel_recover_if_bus_off(struct can_channel *channel)
{
	FDCAN_GlobalTypeDef *can = channel->registers;

	if ((can->CCCR & FDCAN_CCCR_INIT) && (can->PSR & FDCAN_PSR_BO)) {
		can->CCCR &= ~FDCAN_CCCR_INIT;
	}
}

/* A disabled direction must not keep old frames: otherwise RX FIFO0 stays full
 * and, when the bridge is switched on again, stale frames from the past would be
 * sent onto the other bus first. So frames of a disabled direction are released
 * right away without forwarding (the mirror still sees them: the bus still
 * carries them). */
static void can_channel_discard_received(struct can_channel *channel, uint8_t channel_index)
{
	struct received_frame frame;

	while (can_channel_peek_received(channel, &frame)) {
		can_channel_release_received(channel, &frame, channel_index);
	}
}

uint32_t mb_bridge_forward_pending(void)
{
	uint32_t forwarded = 0;

	/* do nothing until mb_bridge_init() has set up the channels */
	if (!bridge_initialized) {
		return 0;
	}

	can_channel_recover_if_bus_off(&channel_a);
	can_channel_recover_if_bus_off(&channel_b);

	if (enabled_directions & MB_BRIDGE_ENABLE_A_TO_B) {
		forwarded += bridge_forward_one_frame(&channel_a, &channel_b, 0, MB_DIR_A2B);
	} else {
		can_channel_discard_received(&channel_a, 0);
	}
	if (enabled_directions & MB_BRIDGE_ENABLE_B_TO_A) {
		forwarded += bridge_forward_one_frame(&channel_b, &channel_a, 1, MB_DIR_B2A);
	} else {
		can_channel_discard_received(&channel_b, 1);
	}
	return forwarded;
}
