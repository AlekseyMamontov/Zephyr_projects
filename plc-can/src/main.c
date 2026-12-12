/*
 * Copyright (c) 2026 Oleksii Mamontov <mamontov1@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 *
 * PLC CAN module 220V: 6 inputs + mains detector, 8 triac outputs, 2 thermocouples over CAN.
 * One loop: received frames, then the periodic jobs of every block, then the watchdog.
 */

#include <zephyr/kernel.h>
#include <zephyr/drivers/watchdog.h>

#include "can_node.h"
#include "inputs.h"
#include "node_address.h"
#include "outputs.h"
#include "status_leds.h"
#include "thermocouples.h"

#define MAIN_LOOP_PERIOD_MS   10
#define WATCHDOG_TIMEOUT_MS   2000

static const struct device *const watchdog_device = DEVICE_DT_GET(DT_ALIAS(watchdog0));
static int watchdog_channel = -1;

static void watchdog_start(void)
{
	const struct wdt_timeout_cfg timeout = {
		.window.max = WATCHDOG_TIMEOUT_MS,
		.flags = WDT_FLAG_RESET_SOC,
	};

	if (!device_is_ready(watchdog_device)) {
		return;
	}

	watchdog_channel = wdt_install_timeout(watchdog_device, &timeout);
	if (watchdog_channel >= 0) {
		wdt_setup(watchdog_device, WDT_OPT_PAUSE_HALTED_BY_DBG);
	}
}

static void watchdog_feed(void)
{
	if (watchdog_channel >= 0) {
		wdt_feed(watchdog_device, watchdog_channel);
	}
}

static void main_handle_frame(const struct can_frame *frame)
{
	if (can_node_handle_network_management(frame)) {
		return;
	}

	if (frame->id == CANOPEN_RECEIVE_PDO1_BASE + can_node_address()) {
		outputs_handle_command(frame);
	}
}

/* Outputs go off on NMT stop and, when the master heartbeat is watched, when the master falls silent */
static void main_apply_safe_state(void)
{
	if (can_node_state_get() == CAN_NODE_STATE_STOPPED || can_node_master_lost()) {
		outputs_switch_off_all();
	}
}

int main(void)
{
	struct can_frame frame;
	bool can_started;

	/* outputs first: off as early as possible after a reset */
	outputs_initialize();
	status_leds_initialize();
	inputs_initialize();

	can_started = can_node_start(node_address_read_from_switch()) == 0;

	watchdog_start();

	for (;;) {
		if (can_node_receive(&frame, K_MSEC(MAIN_LOOP_PERIOD_MS)) == 0) {
			do {
				main_handle_frame(&frame);
			} while (can_node_receive(&frame, K_NO_WAIT) == 0);
		}

		main_apply_safe_state();

		inputs_service();
		thermocouples_service();
		outputs_service();
		can_node_heartbeat_service();

		status_leds_service(!can_started || can_node_bus_has_errors() || can_node_master_lost(),
				    thermocouples_have_fault());

		watchdog_feed();
	}

	return 0;
}
