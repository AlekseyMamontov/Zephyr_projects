/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * MULTI CANBRIDGE ESP32-S3: Wi-Fi access point + small web server demo.
 *
 *  1. Connect to Wi-Fi "MULTI_CANBRIDGE" (password "multicanbridge")
 *  2. Open http://192.168.4.1/
 *  3. SavvyCAN: Add new device connection -> Network (GVRET) -> 192.168.4.1
 *  4. Linux: sudo usbip attach -r 192.168.4.1 -b 1-1  -> can0 (gs_usb, listen-only)
 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/net/http/server.h>

#include "app.h"
#include "can_bus.h"
#include "gvret_server.h"
#include "usbip_server.h"

LOG_MODULE_REGISTER(app_main, LOG_LEVEL_INF);

static const struct gpio_dt_spec led = GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios);
static const struct device *const temp_dev = DEVICE_DT_GET_OR_NULL(DT_NODELABEL(coretemp));
static bool led_state;

void app_led_set(bool on)
{
	led_state = on;
	gpio_pin_set_dt(&led, on);
}

bool app_led_get(void)
{
	return led_state;
}

int app_chip_temp_mc(int *milli_c)
{
	struct sensor_value v;

	if (temp_dev == NULL || !device_is_ready(temp_dev)) {
		return -ENODEV;
	}
	if (sensor_sample_fetch(temp_dev) ||
	    sensor_channel_get(temp_dev, SENSOR_CHAN_DIE_TEMP, &v)) {
		return -EIO;
	}
	*milli_c = (int)sensor_value_to_milli(&v);
	return 0;
}

int main(void)
{
	LOG_INF("MULTI CANBRIDGE ESP32-S3 web demo, board %s", CONFIG_BOARD_TARGET);

	if (gpio_is_ready_dt(&led)) {
		gpio_pin_configure_dt(&led, GPIO_OUTPUT_INACTIVE);
	}

	/* internal CAN bus to the three bridge nodes */
	can_bus_start();

	/* give the Wi-Fi driver time to come up */
	k_sleep(K_SECONDS(2));

	wifi_start();
	http_server_start();

	/* stream of the internal bus for SavvyCAN (GVRET, TCP port 23) */
	gvret_server_start();

	/* virtual gs_usb adapter for Linux (USB/IP, TCP port 3240): can0 */
	usbip_server_start();

	/* short blink every 2 s = firmware is alive (does not change the LED state) */
	while (1) {
		k_sleep(K_MSEC(1950));
		gpio_pin_set_dt(&led, !led_state);
		k_sleep(K_MSEC(50));
		gpio_pin_set_dt(&led, led_state);
	}

	return 0;
}
