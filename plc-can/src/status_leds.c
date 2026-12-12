/*
 * Copyright (c) 2026 Oleksii Mamontov <mamontov1@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>
#include <zephyr/drivers/gpio.h>

#include "can_node.h"
#include "status_leds.h"

static const struct gpio_dt_spec status_led = GPIO_DT_SPEC_GET(DT_ALIAS(led_status), gpios);
static const struct gpio_dt_spec error_led = GPIO_DT_SPEC_GET(DT_ALIAS(led_error), gpios);

int status_leds_initialize(void)
{
	int result = gpio_pin_configure_dt(&status_led, GPIO_OUTPUT_INACTIVE);

	if (result == 0) {
		result = gpio_pin_configure_dt(&error_led, GPIO_OUTPUT_INACTIVE);
	}
	return result;
}

void status_leds_service(bool bus_or_master_fault, bool thermocouple_fault)
{
	int64_t now = k_uptime_get();
	int status_on;
	int error_on;

	switch (can_node_state_get()) {
	case CAN_NODE_STATE_OPERATIONAL:
		status_on = (now / 500) & 1;
		break;
	case CAN_NODE_STATE_PRE_OPERATIONAL:
		status_on = (now / 125) & 1;
		break;
	case CAN_NODE_STATE_STOPPED:
		status_on = 1;
		break;
	default:
		status_on = 0;
		break;
	}

	if (bus_or_master_fault) {
		error_on = 1;
	} else if (thermocouple_fault) {
		error_on = (now / 500) & 1;
	} else {
		error_on = 0;
	}

	gpio_pin_set_dt(&status_led, status_on);
	gpio_pin_set_dt(&error_led, error_on);
}
