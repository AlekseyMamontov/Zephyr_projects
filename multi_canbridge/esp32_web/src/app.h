/*
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef APP_H_
#define APP_H_

#include <stdbool.h>
#include <stddef.h>

/* wifi.c */
int wifi_start(void);
/* Writes "a.b.c.d" of the station link into buf, or "" if not connected */
void wifi_sta_ip(char *buf, size_t len);
int wifi_ap_clients(void);

/* main.c */
void app_led_set(bool on);
bool app_led_get(void);
int app_chip_temp_mc(int *milli_c);

#endif /* APP_H_ */
