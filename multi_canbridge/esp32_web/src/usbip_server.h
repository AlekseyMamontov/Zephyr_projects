/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * USB/IP server: the ESP32 appears to a Linux PC as a USB gs_usb (candleLight)
 * CAN adapter over Wi-Fi, so the kernel's own gs_usb driver creates can0:
 *
 *   sudo modprobe vhci-hcd
 *   usbip list -r 192.168.4.1
 *   sudo usbip attach -r 192.168.4.1 -b 1-1
 *   sudo ip link set can0 type can bitrate 500000 listen-only on
 *   sudo ip link set can0 up && candump can0
 *
 * Transport only: standard USB requests, descriptors and URB plumbing.
 * The gs_usb logic is in gs_usb_device.c.
 *
 * Identifiers are spelled out in full (project naming rule).
 */

#ifndef USBIP_SERVER_H_
#define USBIP_SERVER_H_

#include <stdbool.h>

/* Start the TCP server thread (call once, after the network is up). */
void usbip_server_start(void);

/* true while a PC has the device attached */
bool usbip_server_attached(void);

#endif /* USBIP_SERVER_H_ */
