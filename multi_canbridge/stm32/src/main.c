/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * MULTI CANBRIDGE STM32G473 node firmware (MCU1/MCU2/MCU3 — one build for all three).
 *
 *  - register-level CAN bridge between the two external channels (classic 500k)
 *  - substitution table applied in the hot path (empty by default = pass-through)
 *  - internal control bus (classic 1 Mbit/s) via the Zephyr CAN driver:
 *      ID 0 commands in, status on the node's own ID (1/2/3), optional mirror
 *
 * Identifiers are spelled out in full (project naming rule).
 */

#include <zephyr/kernel.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/logging/log.h>

#include "mb_bridge.h"
#include "mb_internal.h"
#include "mb_node.h"

LOG_MODULE_REGISTER(mb_main, LOG_LEVEL_INF);

static const struct gpio_dt_spec status_led = GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios);

/* The bridge polling loop: a high-priority preemptible thread, so the register
 * hot path runs continuously while the kernel still services the internal-bus
 * driver (IRQ/threads). CPU use is a couple of percent even on a loaded bus. */
static void bridge_poll_thread(void *arg1, void *arg2, void *arg3)
{
	ARG_UNUSED(arg1); ARG_UNUSED(arg2); ARG_UNUSED(arg3);

	for (;;) {
		if (mb_bridge_forward_pending() == 0) {
			/* idle: yield briefly so lower-priority work can run */
			k_usleep(50);
		}
	}
}

K_THREAD_DEFINE(bridge_poll_tid, 1024, bridge_poll_thread, NULL, NULL, NULL,
		2 /* high preemptible priority */, 0, 0);

int main(void)
{
	LOG_INF("MULTI CANBRIDGE node %d starting", MB_NODE_ID);

	/* Configure the LED first and turn it on, so there is a sign of life before
	 * the CAN init runs. Steady LED = reached main but stuck in init;
	 * blinking LED = full start; dark LED = never reached main. */
	if (gpio_is_ready_dt(&status_led)) {
		gpio_pin_configure_dt(&status_led, GPIO_OUTPUT_ACTIVE);
	}

	mb_bridge_init();
	mb_internal_init();

	for (;;) {
		gpio_pin_toggle_dt(&status_led);
		k_msleep(500);
	}
	return 0;
}
