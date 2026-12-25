/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 Oleksii Mamontov <mamontov1@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 *
 * Host side of the lin_usb protocol (CANgaroo LindeApiDriver), shared by the
 * lin-utils tools (lindump, linsend, linctl). Uses libusb.
 */

#ifndef LIN_USB_HOST_H
#define LIN_USB_HOST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <libusb-1.0/libusb.h>

#include "lin_usb_protocol.h"
#include "lin_usb_protocol_ext.h"

#define LIN_IDENTIFIER_MASK 0x3FU
#define LIN_MASTER_REQUEST  0x3CU

struct lin_adapter {
	libusb_context *context;
	libusb_device_handle *handle;
	uint8_t interface_number;
	uint8_t endpoint_in;
	uint8_t endpoint_out;
	bool kernel_driver_detached;
	bool interface_claimed;
};

/*
 * Role of the channel, selects LIN_USB_FLAG_MASTER / LIN_USB_FLAG_LISTEN_ONLY /
 * LIN_USB_FLAG_IGNORE_UNKNOWN_FRAMES
 */
enum lin_channel_role {
	LIN_CHANNEL_ROLE_MONITOR,   /* listen only, never transmits */
	LIN_CHANNEL_ROLE_COMMANDER, /* master: sends the headers of its schedule */
	LIN_CHANNEL_ROLE_RESPONDER, /* slave: answers the headers of its table, reports all */
	/*
	 * Slave as a LIN node: answers and reads only the frames of its table, other
	 * headers are ignored. Needs LIN_USB_FEATURE_FRAME_DIRECTIONS.
	 */
	LIN_CHANNEL_ROLE_STRICT_RESPONDER,
};

/* libusb_init(), exit with a message on failure */
int lin_adapter_initialize(struct lin_adapter *adapter, const char *program_name);

/* Print every connected LIN adapter, returns how many were found */
unsigned int lin_adapter_list(struct lin_adapter *adapter);

/* Open adapter number adapter_index (as in the list) and claim its LIN interface */
int lin_adapter_open(struct lin_adapter *adapter, unsigned int adapter_index,
		     const char *program_name);

/* Release the interface, close the adapter and libusb */
void lin_adapter_close(struct lin_adapter *adapter);

int lin_adapter_control_out(struct lin_adapter *adapter, uint8_t request, uint16_t value,
			    void *data, uint16_t length);
int lin_adapter_control_in(struct lin_adapter *adapter, uint8_t request, uint16_t value,
			   void *data, uint16_t length);

/*
 * Host format + bus configuration. lin_version LIN_USB_VERSION_1_3 makes the
 * adapter use the classic checksum, newer versions the enhanced one.
 */
int lin_channel_configure(struct lin_adapter *adapter, uint8_t channel, uint32_t bitrate,
			  uint8_t lin_version, enum lin_channel_role role,
			  const char *program_name);

/*
 * Feature flags (LIN_USB_FEATURE_*) and slots per schedule table of the
 * adapter, 0 on success. Firmware that reports no slot count gives
 * LIN_USB_MAX_SCHEDULE_ENTRIES.
 */
int lin_adapter_read_device_config(struct lin_adapter *adapter, uint8_t channel,
				   uint32_t *features, unsigned int *schedule_entries);

/* Store one entry of schedule table 0 (commander) or of the response table (responder) */
int lin_channel_set_entry(struct lin_adapter *adapter, uint8_t channel, uint8_t slot,
			  const lin_usb_schedule_entry_t *entry, const char *program_name);

/* Start the channel with entry_count entries of table 0 */
int lin_channel_start(struct lin_adapter *adapter, uint8_t channel, uint8_t entry_count,
		      const char *program_name);

void lin_channel_stop(struct lin_adapter *adapter, uint8_t channel);

/*
 * Read one bus frame of the channel. Returns 1 when a frame was read, 0 on
 * timeout, a negative libusb error otherwise. Set-data acknowledgements and
 * frames of other channels are skipped.
 */
int lin_channel_read_frame(struct lin_adapter *adapter, uint8_t channel,
			   lin_usb_host_frame_t *frame, unsigned int timeout_milliseconds);

/* LIN 2.x protected identifier (identifier + parity bits) */
uint8_t lin_protected_identifier(uint8_t identifier);

/* Print "linN  RX|TX  ID  [len]  data  checksum/flags" without a newline */
void lin_print_frame(const lin_usb_host_frame_t *frame, bool show_protected_identifier);

#endif /* LIN_USB_HOST_H */
