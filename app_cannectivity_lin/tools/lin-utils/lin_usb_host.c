/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 Oleksii Mamontov <mamontov1@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 *
 * Host side of the lin_usb protocol, shared by lindump, linsend and linctl.
 * The requests are the same as in the CANgaroo LindeApiDriver sample.
 */

#include "lin_usb_host.h"

#include <endian.h>
#include <stdio.h>
#include <string.h>

/* bmRequestType of the lin_usb vendor requests (to the interface) */
#define REQUEST_TYPE_VENDOR_INTERFACE_OUT 0x41U
#define REQUEST_TYPE_VENDOR_INTERFACE_IN  0xC1U

#define CONTROL_TIMEOUT_MILLISECONDS 1000U

/* USB IDs that may carry the lin_usb interface */
struct usb_identifier {
	uint16_t vendor_identifier;
	uint16_t product_identifier;
};

static const struct usb_identifier known_usb_identifiers[] = {
	{0x1d50, 0x606f}, /* candleLight / gs_usb ID, used by app_cannectivity_lin */
	{0x1209, 0xca01}, /* CANnectivity ID */
};

static bool is_known_usb_identifier(const struct libusb_device_descriptor *descriptor)
{
	for (size_t index = 0; index < sizeof(known_usb_identifiers) / sizeof(known_usb_identifiers[0]);
	     index++) {
		if (descriptor->idVendor == known_usb_identifiers[index].vendor_identifier &&
		    descriptor->idProduct == known_usb_identifiers[index].product_identifier) {
			return true;
		}
	}

	return false;
}

/* Find the lin_usb interface (vendor class, subclass 0xFF, protocol 0x01) */
static bool find_lin_interface(libusb_device *device, uint8_t *interface_number,
			       uint8_t *endpoint_in, uint8_t *endpoint_out)
{
	struct libusb_config_descriptor *configuration = NULL;
	bool found = false;

	if (libusb_get_active_config_descriptor(device, &configuration) != 0) {
		return false;
	}

	for (uint8_t interface_index = 0; interface_index < configuration->bNumInterfaces && !found;
	     interface_index++) {
		const struct libusb_interface *usb_interface =
			&configuration->interface[interface_index];

		for (int setting = 0; setting < usb_interface->num_altsetting && !found; setting++) {
			const struct libusb_interface_descriptor *alternate =
				&usb_interface->altsetting[setting];

			if (alternate->bInterfaceClass != LIBUSB_CLASS_VENDOR_SPEC ||
			    alternate->bInterfaceSubClass != 0xFFU ||
			    alternate->bInterfaceProtocol != LIN_USB_ITF_PROTOCOL) {
				continue;
			}

			*interface_number = alternate->bInterfaceNumber;
			for (uint8_t endpoint = 0; endpoint < alternate->bNumEndpoints; endpoint++) {
				uint8_t address = alternate->endpoint[endpoint].bEndpointAddress;

				if ((address & LIBUSB_ENDPOINT_DIR_MASK) == LIBUSB_ENDPOINT_IN) {
					*endpoint_in = address;
				} else {
					*endpoint_out = address;
				}
			}
			found = true;
		}
	}

	libusb_free_config_descriptor(configuration);

	return found;
}

static void read_product_string(libusb_device *device, char *text, size_t text_size)
{
	struct libusb_device_descriptor descriptor;
	libusb_device_handle *handle = NULL;

	snprintf(text, text_size, "?");
	if (libusb_get_device_descriptor(device, &descriptor) != 0 ||
	    libusb_open(device, &handle) != 0) {
		return;
	}

	if (descriptor.iProduct != 0U) {
		(void)libusb_get_string_descriptor_ascii(handle, descriptor.iProduct,
							 (unsigned char *)text, (int)text_size);
	}
	libusb_close(handle);
}

/*
 * Walk the LIN adapters. With list_only every adapter is printed, otherwise the
 * adapter number wanted_index is returned (NULL when there is none).
 */
static libusb_device *find_adapter(libusb_device **device_list, ssize_t device_count,
				   bool list_only, unsigned int wanted_index,
				   unsigned int *adapter_count)
{
	unsigned int adapter_index = 0;

	for (ssize_t index = 0; index < device_count; index++) {
		libusb_device *device = device_list[index];
		struct libusb_device_descriptor descriptor;
		uint8_t interface_number;
		uint8_t endpoint_in = 0;
		uint8_t endpoint_out = 0;

		if (libusb_get_device_descriptor(device, &descriptor) != 0 ||
		    !is_known_usb_identifier(&descriptor) ||
		    !find_lin_interface(device, &interface_number, &endpoint_in, &endpoint_out)) {
			continue;
		}

		if (list_only) {
			char product[64];

			read_product_string(device, product, sizeof(product));
			printf("%u: bus %03u device %03u  %04x:%04x  %s\n", adapter_index,
			       libusb_get_bus_number(device), libusb_get_device_address(device),
			       descriptor.idVendor, descriptor.idProduct, product);
		} else if (adapter_index == wanted_index) {
			return device;
		}
		adapter_index++;
	}

	if (adapter_count != NULL) {
		*adapter_count = adapter_index;
	}

	return NULL;
}

int lin_adapter_initialize(struct lin_adapter *adapter, const char *program_name)
{
	memset(adapter, 0, sizeof(*adapter));
	if (libusb_init(&adapter->context) != 0) {
		fprintf(stderr, "%s: libusb initialisation failed\n", program_name);
		return -1;
	}

	return 0;
}

unsigned int lin_adapter_list(struct lin_adapter *adapter)
{
	libusb_device **device_list = NULL;
	ssize_t device_count = libusb_get_device_list(adapter->context, &device_list);
	unsigned int adapter_count = 0;

	if (device_count < 0) {
		return 0;
	}

	(void)find_adapter(device_list, device_count, true, 0, &adapter_count);
	libusb_free_device_list(device_list, 1);
	if (adapter_count == 0U) {
		printf("no LIN adapter found\n");
	}

	return adapter_count;
}

int lin_adapter_open(struct lin_adapter *adapter, unsigned int adapter_index,
		     const char *program_name)
{
	libusb_device **device_list = NULL;
	libusb_device *device;
	ssize_t device_count;
	int result;

	device_count = libusb_get_device_list(adapter->context, &device_list);
	if (device_count < 0) {
		fprintf(stderr, "%s: cannot list USB devices: %s\n", program_name,
			libusb_strerror((int)device_count));
		return -1;
	}

	device = find_adapter(device_list, device_count, false, adapter_index, NULL);
	if (device == NULL) {
		fprintf(stderr, "%s: LIN adapter %u not found (see %s -l)\n", program_name,
			adapter_index, program_name);
		libusb_free_device_list(device_list, 1);
		return -1;
	}

	(void)find_lin_interface(device, &adapter->interface_number, &adapter->endpoint_in,
				 &adapter->endpoint_out);
	result = libusb_open(device, &adapter->handle);
	libusb_free_device_list(device_list, 1);
	if (result != 0) {
		fprintf(stderr, "%s: cannot open the adapter: %s%s\n", program_name,
			libusb_strerror(result),
			result == LIBUSB_ERROR_ACCESS ? " (udev rule installed?)" : "");
		adapter->handle = NULL;
		return -1;
	}

	if (libusb_kernel_driver_active(adapter->handle, adapter->interface_number) == 1) {
		if (libusb_detach_kernel_driver(adapter->handle, adapter->interface_number) == 0) {
			adapter->kernel_driver_detached = true;
		}
	}

	result = libusb_claim_interface(adapter->handle, adapter->interface_number);
	if (result != 0) {
		fprintf(stderr, "%s: cannot claim the LIN interface: %s%s\n", program_name,
			libusb_strerror(result),
			result == LIBUSB_ERROR_BUSY ? " (used by CANgaroo or another program?)" : "");
		return -1;
	}
	adapter->interface_claimed = true;

	return 0;
}

void lin_adapter_close(struct lin_adapter *adapter)
{
	if (adapter->handle != NULL) {
		if (adapter->interface_claimed) {
			(void)libusb_release_interface(adapter->handle, adapter->interface_number);
		}
		if (adapter->kernel_driver_detached) {
			(void)libusb_attach_kernel_driver(adapter->handle,
							  adapter->interface_number);
		}
		libusb_close(adapter->handle);
		adapter->handle = NULL;
	}

	if (adapter->context != NULL) {
		libusb_exit(adapter->context);
		adapter->context = NULL;
	}
}

int lin_adapter_control_out(struct lin_adapter *adapter, uint8_t request, uint16_t value,
			    void *data, uint16_t length)
{
	int result = libusb_control_transfer(adapter->handle, REQUEST_TYPE_VENDOR_INTERFACE_OUT,
					     request, value, adapter->interface_number, data,
					     length, CONTROL_TIMEOUT_MILLISECONDS);

	return result < 0 ? result : 0;
}

int lin_adapter_control_in(struct lin_adapter *adapter, uint8_t request, uint16_t value,
			   void *data, uint16_t length)
{
	int result = libusb_control_transfer(adapter->handle, REQUEST_TYPE_VENDOR_INTERFACE_IN,
					     request, value, adapter->interface_number, data,
					     length, CONTROL_TIMEOUT_MILLISECONDS);

	return result < 0 ? result : 0;
}

int lin_channel_configure(struct lin_adapter *adapter, uint8_t channel, uint32_t bitrate,
			  uint8_t lin_version, enum lin_channel_role role,
			  const char *program_name)
{
	lin_usb_host_config_t host_configuration = {.byte_order = 0xEFU};
	lin_usb_bus_config_t bus_configuration = {0};
	int result;

	result = lin_adapter_control_out(adapter, LIN_USB_BREQ_HOST_FORMAT, channel,
					 &host_configuration, sizeof(host_configuration));
	if (result != 0) {
		fprintf(stderr, "%s: host format request failed: %s\n", program_name,
			libusb_strerror(result));
		return -1;
	}

	bus_configuration.baudrate = htole32(bitrate);
	bus_configuration.lin_version = lin_version;
	bus_configuration.flags = role == LIN_CHANNEL_ROLE_MONITOR     ? LIN_USB_FLAG_LISTEN_ONLY
				  : role == LIN_CHANNEL_ROLE_COMMANDER ? LIN_USB_FLAG_MASTER
				  : role == LIN_CHANNEL_ROLE_STRICT_RESPONDER
					  ? LIN_USB_FLAG_IGNORE_UNKNOWN_FRAMES
					  : 0U;
	result = lin_adapter_control_out(adapter, LIN_USB_BREQ_BAUDRATE, channel,
					 &bus_configuration, sizeof(bus_configuration));
	if (result != 0) {
		fprintf(stderr, "%s: bus configuration rejected: %s\n", program_name,
			libusb_strerror(result));
		return -1;
	}

	return 0;
}

int lin_adapter_read_device_config(struct lin_adapter *adapter, uint8_t channel,
				   uint32_t *features, unsigned int *schedule_entries)
{
	lin_usb_device_config_t configuration = {0};

	if (lin_adapter_control_in(adapter, LIN_USB_BREQ_DEVICE_CONFIG, channel, &configuration,
				   sizeof(configuration)) != 0) {
		return -1;
	}
	*features = le32toh(configuration.features);
	*schedule_entries = configuration.schedule_entries != 0U
				    ? configuration.schedule_entries
				    : LIN_USB_MAX_SCHEDULE_ENTRIES;

	return 0;
}

int lin_channel_set_entry(struct lin_adapter *adapter, uint8_t channel, uint8_t slot,
			  const lin_usb_schedule_entry_t *entry, const char *program_name)
{
	lin_usb_schedule_entry_t copy = *entry;
	int result;

	/* wValue: slot index in the high byte, channel in the low byte */
	result = lin_adapter_control_out(adapter, LIN_USB_BREQ_SCHEDULE,
					 (uint16_t)((slot << 8) | channel), &copy, sizeof(copy));
	if (result != 0) {
		fprintf(stderr, "%s: schedule entry rejected: %s\n", program_name,
			libusb_strerror(result));
		return -1;
	}

	return 0;
}

int lin_channel_start(struct lin_adapter *adapter, uint8_t channel, uint8_t entry_count,
		      const char *program_name)
{
	lin_usb_mode_t mode = {.mode = LIN_USB_MODE_START, .table_id = 0U,
			       .entry_count = entry_count};
	int result = lin_adapter_control_out(adapter, LIN_USB_BREQ_MODE, channel, &mode,
					     sizeof(mode));

	if (result != 0) {
		fprintf(stderr, "%s: start rejected: %s\n", program_name, libusb_strerror(result));
		return -1;
	}

	return 0;
}

void lin_channel_stop(struct lin_adapter *adapter, uint8_t channel)
{
	lin_usb_mode_t mode = {.mode = LIN_USB_MODE_STOP};

	(void)lin_adapter_control_out(adapter, LIN_USB_BREQ_MODE, channel, &mode, sizeof(mode));
}

int lin_channel_read_frame(struct lin_adapter *adapter, uint8_t channel,
			   lin_usb_host_frame_t *frame, unsigned int timeout_milliseconds)
{
	int transferred = 0;
	int result = libusb_bulk_transfer(adapter->handle, adapter->endpoint_in,
					  (unsigned char *)frame, sizeof(*frame), &transferred,
					  timeout_milliseconds);

	if (result == LIBUSB_ERROR_TIMEOUT || result == LIBUSB_ERROR_INTERRUPTED) {
		return 0;
	}
	if (result != 0) {
		return result;
	}
	if (transferred != (int)sizeof(*frame) || le32toh(frame->echo_id) != LIN_USB_ECHO_ID_RX ||
	    frame->channel != channel) {
		return 0;
	}

	return 1;
}

uint8_t lin_protected_identifier(uint8_t identifier)
{
	uint8_t bit = identifier;
	uint8_t parity0 = ((bit >> 0) ^ (bit >> 1) ^ (bit >> 2) ^ (bit >> 4)) & 1U;
	uint8_t parity1 = ~((bit >> 1) ^ (bit >> 3) ^ (bit >> 4) ^ (bit >> 5)) & 1U;

	return (uint8_t)(identifier | (parity0 << 6) | (parity1 << 7));
}

void lin_print_frame(const lin_usb_host_frame_t *frame, bool show_protected_identifier)
{
	bool received = (frame->flags & LIN_USB_FRAME_FLAG_SUBSCRIBER) != 0U;
	bool error = (frame->flags & LIN_USB_FRAME_FLAG_ERROR) != 0U;
	uint8_t identifier = frame->lin_id & LIN_IDENTIFIER_MASK;
	uint8_t length = frame->dlc > 8U ? 8U : frame->dlc;

	printf("lin%u  %s  ", frame->channel, received ? "RX" : "TX");

	if (frame->flags & LIN_USB_FRAME_FLAG_WAKEUP) {
		printf("--  WAKEUP");
		return;
	}

	printf("%02X", identifier);
	if (show_protected_identifier) {
		printf(" (PID %02X)", lin_protected_identifier(identifier));
	}

	if (error && (frame->flags & LIN_USB_FRAME_FLAG_RESPONDED) == 0U) {
		printf("  [%u]  ERROR: no response", length);
		return;
	}

	printf("  [%u] ", length);
	for (uint8_t index = 0; index < length; index++) {
		printf(" %02X", frame->data[index]);
	}
	for (uint8_t index = length; index < 8U; index++) {
		printf("   ");
	}

	if (error) {
		/* Error in the response: a framing error comes without data */
		printf("  ERROR: %s", length == 0U ? "framing" : "checksum or length");
	} else if (frame->flags & LIN_USB_FRAME_FLAG_VALID) {
		printf("  %s", (frame->flags & LIN_USB_FRAME_FLAG_ENHANCED_CS) ? "enhanced"
									    : "classic");
	}

	if (frame->flags & LIN_USB_FRAME_FLAG_SLEEP) {
		printf("  SLEEP");
	}
}
