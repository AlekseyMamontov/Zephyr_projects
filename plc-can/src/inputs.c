/*
 * Copyright (c) 2026 Oleksii Mamontov <mamontov1@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 *
 * Inputs 1..6 and the mains detector through the Zephyr gpio-keys driver (debounce in the devicetree).
 * The input byte goes out at once on every change and again every CONFIG_PLC_INPUTS_PERIOD_MS,
 * so a lost frame is repaired by the next one and the receiver always resynchronises.
 */

#include <zephyr/kernel.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/input/input.h>
#include <zephyr/dt-bindings/input/input-event-codes.h>

#include "can_node.h"
#include "inputs.h"

struct input_bit {
	uint16_t key_code;
	uint8_t bit;
	struct gpio_dt_spec pin;
};

#define INPUT_BIT(label, code, bit_number) \
	{ .key_code = (code), .bit = (bit_number), .pin = GPIO_DT_SPEC_GET(DT_NODELABEL(label), gpios) }

static const struct input_bit input_bits[] = {
	INPUT_BIT(input1, INPUT_KEY_1, 0),
	INPUT_BIT(input2, INPUT_KEY_2, 1),
	INPUT_BIT(input3, INPUT_KEY_3, 2),
	INPUT_BIT(input4, INPUT_KEY_4, 3),
	INPUT_BIT(input5, INPUT_KEY_5, 4),
	INPUT_BIT(input6, INPUT_KEY_6, 7),
	INPUT_BIT(mains_present, INPUT_KEY_POWER, INPUTS_BIT_MAINS),
};

static atomic_t frame_byte;
static atomic_t changed;

static struct can_node_transmit_slot inputs_slot;
static int64_t next_periodic_time;

/* gpio-keys reports a debounced change: value 1 = key pressed = contact closed = pin low = bit 0 */
static void inputs_handle_event(struct input_event *event, void *user_data)
{
	ARG_UNUSED(user_data);

	if (event->type != INPUT_EV_KEY) {
		return;
	}

	for (size_t index = 0; index < ARRAY_SIZE(input_bits); index++) {
		if (input_bits[index].key_code != event->code) {
			continue;
		}
		if (event->value != 0) {
			atomic_clear_bit(&frame_byte, input_bits[index].bit);
		} else {
			atomic_set_bit(&frame_byte, input_bits[index].bit);
		}
		atomic_set(&changed, 1);
		break;
	}
}

INPUT_CALLBACK_DEFINE(NULL, inputs_handle_event, NULL);

int inputs_initialize(void)
{
	atomic_val_t initial_byte = 0;

	for (size_t index = 0; index < ARRAY_SIZE(input_bits); index++) {
		int closed = gpio_pin_get_dt(&input_bits[index].pin);

		if (closed < 0) {
			return closed;
		}
		if (closed == 0) {
			initial_byte |= BIT(input_bits[index].bit);
		}
	}

	atomic_set(&frame_byte, initial_byte);
	atomic_set(&changed, 1);
	return 0;
}

uint8_t inputs_frame_byte(void)
{
	return (uint8_t)atomic_get(&frame_byte);
}

void inputs_service(void)
{
	int64_t now = k_uptime_get();
	bool send_now = atomic_set(&changed, 0) != 0;

	if (now >= next_periodic_time) {
		send_now = true;
	}

	if (!send_now || !can_node_is_operational()) {
		can_node_transmit_service(&inputs_slot);
		return;
	}

	next_periodic_time = now + CONFIG_PLC_INPUTS_PERIOD_MS;

	inputs_slot.frame.id = CANOPEN_TRANSMIT_PDO1_BASE + can_node_address();
	inputs_slot.frame.dlc = 1;
	inputs_slot.frame.data[0] = inputs_frame_byte();
	can_node_transmit_request(&inputs_slot);
}
