/*
 * Copyright (c) 2026 Oleksii Mamontov <mamontov1@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 *
 * Node address from the DIP switch SW1 through the 74HC165 shift register.
 * The bit order is the same as in the CMSIS firmware: the first bit shifted out is bit 0.
 */

#include <zephyr/kernel.h>
#include <zephyr/drivers/gpio.h>

#include "node_address.h"

#define USER_NODE DT_PATH(zephyr_user)

static const struct gpio_dt_spec address_data = GPIO_DT_SPEC_GET(USER_NODE, address_data_gpios);
static const struct gpio_dt_spec address_clock = GPIO_DT_SPEC_GET(USER_NODE, address_clock_gpios);
static const struct gpio_dt_spec address_load = GPIO_DT_SPEC_GET(USER_NODE, address_load_gpios);

uint8_t node_address_read_from_switch(void)
{
	uint8_t switch_value = 0;

	gpio_pin_configure_dt(&address_data, GPIO_INPUT);
	gpio_pin_configure_dt(&address_clock, GPIO_OUTPUT_ACTIVE);
	gpio_pin_configure_dt(&address_load, GPIO_OUTPUT_INACTIVE);

	/* parallel load: PL low, then high (the pin is active low in the devicetree) */
	gpio_pin_set_dt(&address_load, 1);
	k_busy_wait(1);
	gpio_pin_set_dt(&address_load, 0);
	k_busy_wait(1);

	for (uint8_t bit = 0; bit < 8; bit++) {
		if (gpio_pin_get_dt(&address_data) > 0) {
			switch_value |= BIT(bit);
		}
		gpio_pin_set_dt(&address_clock, 0);
		k_busy_wait(1);
		gpio_pin_set_dt(&address_clock, 1);
		k_busy_wait(1);
	}

	/* bit 7 selected the bus speed in older boards; the CMSIS firmware ignored it, so does this one */
	uint8_t node_address = switch_value & 0x7F;

	if (node_address == 0) {
		node_address = CONFIG_PLC_NODE_ADDRESS_DEFAULT;
	}

	return node_address;
}
