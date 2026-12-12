/*
 * Copyright (c) 2026 Oleksii Mamontov <mamontov1@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 *
 * Two K-type thermocouples through MAX6675 and the Zephyr sensor driver.
 * Temperatures go out every period (the CMSIS firmware sent them only on change and lost
 * the frame when the controller was busy). An open thermocouple is sent as a fault code.
 */

#include <zephyr/kernel.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/sys/byteorder.h>

#include "can_node.h"
#include "thermocouples.h"

#define THERMOCOUPLES_COUNT 2

static const struct device *const thermocouple_devices[THERMOCOUPLES_COUNT] = {
	DEVICE_DT_GET(DT_ALIAS(thermocouple1)),
	DEVICE_DT_GET(DT_ALIAS(thermocouple2)),
};

static uint16_t temperatures[THERMOCOUPLES_COUNT] = {
	THERMOCOUPLE_TEMPERATURE_FAULT,
	THERMOCOUPLE_TEMPERATURE_FAULT,
};

static struct can_node_transmit_slot temperature_slot;
/* the first conversion of the MAX6675 is ready about 220 ms after power-up */
static int64_t next_read_time = CONFIG_PLC_TEMPERATURE_PERIOD_MS;

/* Whole degrees C, the same resolution as the CMSIS firmware (raw value >> 5) */
static uint16_t thermocouples_read_temperature(const struct device *device)
{
	struct sensor_value value;

	if (!device_is_ready(device)) {
		return THERMOCOUPLE_TEMPERATURE_FAULT;
	}

	/* -ENOENT: the MAX6675 reports an open thermocouple */
	if (sensor_sample_fetch(device) != 0) {
		return THERMOCOUPLE_TEMPERATURE_FAULT;
	}

	if (sensor_channel_get(device, SENSOR_CHAN_AMBIENT_TEMP, &value) != 0) {
		return THERMOCOUPLE_TEMPERATURE_FAULT;
	}

	return (value.val1 < 0) ? 0 : (uint16_t)value.val1;
}

void thermocouples_service(void)
{
	can_node_transmit_service(&temperature_slot);

	int64_t now = k_uptime_get();

	if (now < next_read_time) {
		return;
	}

	/* the MAX6675 needs up to 220 ms per conversion, a read in between restarts it */
	next_read_time = now + CONFIG_PLC_TEMPERATURE_PERIOD_MS;

	for (size_t index = 0; index < THERMOCOUPLES_COUNT; index++) {
		temperatures[index] = thermocouples_read_temperature(thermocouple_devices[index]);
	}

	if (!can_node_is_operational()) {
		return;
	}

	temperature_slot.frame.id = CANOPEN_TRANSMIT_PDO2_BASE + can_node_address();
	temperature_slot.frame.dlc = 4;
	sys_put_le16(temperatures[0], &temperature_slot.frame.data[0]);
	sys_put_le16(temperatures[1], &temperature_slot.frame.data[2]);
	can_node_transmit_request(&temperature_slot);
}

bool thermocouples_have_fault(void)
{
	for (size_t index = 0; index < THERMOCOUPLES_COUNT; index++) {
		if (temperatures[index] == THERMOCOUPLE_TEMPERATURE_FAULT) {
			return true;
		}
	}
	return false;
}
