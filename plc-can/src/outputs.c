/*
 * Copyright (c) 2026 Oleksii Mamontov <mamontov1@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 *
 * 8 triac outputs: PA0..PA7 -> ULN2803 -> MOC3063 (some boards MOC3051) -> BTA204.
 * The command format is the one the panel already sends: value byte + mask byte.
 */

#include <zephyr/kernel.h>
#include <zephyr/drivers/gpio.h>

#include "can_node.h"
#include "inputs.h"
#include "outputs.h"

#define USER_NODE DT_PATH(zephyr_user)

#define OUTPUT_SPEC(node_id, property, index) GPIO_DT_SPEC_GET_BY_IDX(node_id, property, index),

static const struct gpio_dt_spec output_pins[OUTPUTS_COUNT] = {
	DT_FOREACH_PROP_ELEM(USER_NODE, output_gpios, OUTPUT_SPEC)
};

BUILD_ASSERT(DT_PROP_LEN(USER_NODE, output_gpios) == OUTPUTS_COUNT, "8 output pins expected");

static uint8_t output_state;
static struct can_node_transmit_slot output_state_slot;

int outputs_initialize(void)
{
	for (size_t index = 0; index < OUTPUTS_COUNT; index++) {
		if (!gpio_is_ready_dt(&output_pins[index])) {
			return -ENODEV;
		}
		int result = gpio_pin_configure_dt(&output_pins[index], GPIO_OUTPUT_INACTIVE);

		if (result != 0) {
			return result;
		}
	}

	output_state = 0;
	return 0;
}

static void outputs_apply(uint8_t new_state)
{
	for (size_t index = 0; index < OUTPUTS_COUNT; index++) {
		if ((new_state ^ output_state) & BIT(index)) {
			gpio_pin_set_dt(&output_pins[index], (new_state & BIT(index)) ? 1 : 0);
		}
	}
	output_state = new_state;
}

static void outputs_send_state(void)
{
	output_state_slot.frame.id = CANOPEN_TRANSMIT_PDO3_BASE + can_node_address();
	output_state_slot.frame.dlc = 2;
	output_state_slot.frame.data[0] = output_state;
	output_state_slot.frame.data[1] = inputs_frame_byte();
	can_node_transmit_request(&output_state_slot);
}

void outputs_handle_command(const struct can_frame *frame)
{
	if (frame->dlc == 0 || !can_node_is_operational()) {
		return;
	}

	uint8_t value = frame->data[0];
	uint8_t mask = (frame->dlc > 1) ? frame->data[1] : 0xFF;

	if (mask == 0) {
		outputs_send_state();
		return;
	}

	outputs_apply((output_state & ~mask) | (value & mask));
}

void outputs_switch_off_all(void)
{
	if (output_state != 0) {
		outputs_apply(0);
	}
}

uint8_t outputs_current_state(void)
{
	return output_state;
}

void outputs_service(void)
{
	can_node_transmit_service(&output_state_slot);
}
