/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * gs_usb (Geschwister Schneider / candleLight) device logic, independent of
 * the transport. The transport (today USB/IP over Wi-Fi, see usbip_server.c;
 * later possibly the real USB port) only moves control requests and bulk
 * packets; everything gs_usb-specific lives here.
 *
 * One CAN channel for now, in LISTEN-ONLY mode: it carries the mirror stream
 * (the external channel chosen with the Mirror buttons on the web page).
 * Frames sent by the host are discarded (counted). Each one still gets its
 * echo, otherwise the Linux driver's transmit queue would stop.
 *
 * Wire format: little endian, as negotiated with GS_USB_REQUEST_HOST_FORMAT.
 * Request codes and structures follow the gs_usb protocol as used by the Linux
 * gs_usb driver and CANnectivity.
 *
 * Identifiers are spelled out in full (project naming rule).
 */

#ifndef GS_USB_DEVICE_H_
#define GS_USB_DEVICE_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* one classic host frame: header (12 bytes) + 8 data bytes, no timestamp */
#define GS_USB_DEVICE_HOST_FRAME_SIZE 20u

/* Vendor control request on the gs_usb interface.
 * Returns the number of bytes written to `buffer` (IN) or 0 (OUT) on success,
 * a negative value to stall the request. */
int gs_usb_device_control_in(uint8_t request, uint16_t value, uint8_t *buffer, size_t length);
int gs_usb_device_control_out(uint8_t request, uint16_t value, const uint8_t *data,
			      size_t length);

/* A bulk OUT packet from the host (a frame to transmit): listen-only, so it is
 * discarded; only its echo goes back. */
void gs_usb_device_host_frame_out(const uint8_t *data, size_t length);

/* Next bulk IN packet for the host (echoes first, then received frames).
 * Returns its length, or 0 when nothing is waiting. */
size_t gs_usb_device_next_in_packet(uint8_t *buffer, size_t size);

/* Offer one received frame from the internal bus. Safe in interrupt context;
 * dropped unless a host has started the channel. */
void gs_usb_device_offer_frame(uint32_t identifier, bool extended_id, bool remote,
			       const uint8_t *data, uint8_t data_length);

/* Host went away: stop the channel and forget queued packets. */
void gs_usb_device_reset(void);

struct gs_usb_device_statistics {
	bool channel_started;
	uint32_t bitrate;               /* from the host's bit timing, 0 = not set */
	uint32_t frames_to_host;
	uint32_t frames_dropped;        /* queue full: Wi-Fi slower than the bus */
	uint32_t host_frames_discarded; /* listen-only: frames the host sent, not transmitted */
};

void gs_usb_device_get_statistics(struct gs_usb_device_statistics *statistics);

#endif /* GS_USB_DEVICE_H_ */
