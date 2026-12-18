/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 Oleksii Mamontov <mamontov1@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 *
 * lindump - print the frames of a LIN bus, in the spirit of candump.
 *
 * Talks to a LIN adapter with the lin_usb protocol (CANgaroo LindeApiDriver,
 * by Schildkroet) through libusb. The channel is put into monitor mode
 * (listen only): the adapter never transmits, every frame on the bus is shown.
 *
 * Build:  cmake -B build && cmake --build build   (needs libusb-1.0 development files)
 * Run:    ./build/lindump -l   (list adapters)
 *         ./build/lindump      (first adapter, channel 0, 19200 bit/s)
 *         ./build/lindump -T   (table: one line per LIN ID, changes in green)
 */

#include <endian.h>
#include <errno.h>
#include <getopt.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include <libusb-1.0/libusb.h>

#include "lin_usb_protocol.h"

/* bmRequestType of the lin_usb vendor requests (to the interface) */
#define REQUEST_TYPE_VENDOR_INTERFACE_OUT 0x41U
#define REQUEST_TYPE_VENDOR_INTERFACE_IN  0xC1U

#define CONTROL_TIMEOUT_MILLISECONDS   1000U
#define BULK_READ_TIMEOUT_MILLISECONDS 100U

#define LIN_IDENTIFIER_MASK 0x3FU
#define LIN_MASTER_REQUEST  0x3CU

/* USB IDs that may carry the lin_usb interface */
struct usb_identifier {
	uint16_t vendor_identifier;
	uint16_t product_identifier;
};

static const struct usb_identifier known_usb_identifiers[] = {
	{0x1d50, 0x606f}, /* candleLight / gs_usb ID, used by app_cannectivity_lin */
	{0x1209, 0xca01}, /* CANnectivity ID */
};

enum timestamp_format {
	TIMESTAMP_NONE,
	TIMESTAMP_ZERO,     /* -t z: seconds since the first frame (device clock) */
	TIMESTAMP_DELTA,    /* -t d: seconds since the previous frame (device clock) */
	TIMESTAMP_ABSOLUTE, /* -t a: host wall-clock time */
};

struct program_options {
	bool list_adapters;
	unsigned int adapter_index;
	uint8_t channel;
	uint32_t bitrate;
	enum timestamp_format timestamp_format;
	bool show_protected_identifier;
	bool errors_only;
	unsigned long frame_count_limit;
	bool table_mode;
};

struct lin_adapter {
	libusb_context *context;
	libusb_device_handle *handle;
	uint8_t interface_number;
	uint8_t endpoint_in;
	uint8_t endpoint_out;
	bool kernel_driver_detached;
	bool interface_claimed;
};

static volatile sig_atomic_t stop_requested;

static void handle_stop_signal(int signal_number)
{
	(void)signal_number;
	stop_requested = 1;
}

static void print_usage(const char *program_name)
{
	fprintf(stderr,
		"Usage: %s [options]\n"
		"\n"
		"Print the frames of a LIN bus (monitor mode, the adapter never transmits).\n"
		"\n"
		"Options:\n"
		"  -l          list the connected LIN adapters and exit\n"
		"  -a INDEX    adapter index from -l (default 0)\n"
		"  -c CHANNEL  LIN channel of the adapter (default 0)\n"
		"  -b BITRATE  bus bitrate in bit/s (default 19200)\n"
		"  -t TYPE     timestamp: z = since first frame (default), d = delta,\n"
		"              a = host wall-clock time, n = none\n"
		"  -x          also show the protected identifier (PID)\n"
		"  -e          show only frames with errors\n"
		"  -n COUNT    exit after COUNT frames\n"
		"  -T          table mode: one line per LIN ID, changed bytes in green\n"
		"  -h          this help\n"
		"\n"
		"Output: (time)  linN  RX|TX  ID  [length]  data  checksum/flags\n",
		program_name);
}

/* ------------------------------------------------------------------------- */
/* USB access                                                                */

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
				   bool list_only, unsigned int wanted_index)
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

	if (list_only && adapter_index == 0U) {
		printf("no LIN adapter found\n");
	}

	return NULL;
}

static int control_out(struct lin_adapter *adapter, uint8_t request, uint16_t value, void *data,
		       uint16_t length)
{
	int result = libusb_control_transfer(adapter->handle, REQUEST_TYPE_VENDOR_INTERFACE_OUT,
					     request, value, adapter->interface_number, data,
					     length, CONTROL_TIMEOUT_MILLISECONDS);

	return result < 0 ? result : 0;
}

static int control_in(struct lin_adapter *adapter, uint8_t request, uint16_t value, void *data,
		      uint16_t length)
{
	int result = libusb_control_transfer(adapter->handle, REQUEST_TYPE_VENDOR_INTERFACE_IN,
					     request, value, adapter->interface_number, data,
					     length, CONTROL_TIMEOUT_MILLISECONDS);

	return result < 0 ? result : 0;
}

static int adapter_open(struct lin_adapter *adapter, unsigned int adapter_index)
{
	libusb_device **device_list = NULL;
	libusb_device *device;
	ssize_t device_count;
	int result;

	device_count = libusb_get_device_list(adapter->context, &device_list);
	if (device_count < 0) {
		fprintf(stderr, "lindump: cannot list USB devices: %s\n",
			libusb_strerror((int)device_count));
		return -1;
	}

	device = find_adapter(device_list, device_count, false, adapter_index);
	if (device == NULL) {
		fprintf(stderr, "lindump: LIN adapter %u not found (see lindump -l)\n",
			adapter_index);
		libusb_free_device_list(device_list, 1);
		return -1;
	}

	(void)find_lin_interface(device, &adapter->interface_number, &adapter->endpoint_in,
				 &adapter->endpoint_out);
	result = libusb_open(device, &adapter->handle);
	libusb_free_device_list(device_list, 1);
	if (result != 0) {
		fprintf(stderr, "lindump: cannot open the adapter: %s%s\n", libusb_strerror(result),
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
		fprintf(stderr, "lindump: cannot claim the LIN interface: %s%s\n",
			libusb_strerror(result),
			result == LIBUSB_ERROR_BUSY ? " (used by CANgaroo or another program?)" : "");
		return -1;
	}
	adapter->interface_claimed = true;

	return 0;
}

static void adapter_close(struct lin_adapter *adapter)
{
	if (adapter->handle == NULL) {
		return;
	}

	if (adapter->interface_claimed) {
		(void)libusb_release_interface(adapter->handle, adapter->interface_number);
	}
	if (adapter->kernel_driver_detached) {
		(void)libusb_attach_kernel_driver(adapter->handle, adapter->interface_number);
	}
	libusb_close(adapter->handle);
	adapter->handle = NULL;
}

/* Configure the channel as a bus monitor and start it */
static int channel_start_monitor(struct lin_adapter *adapter, uint8_t channel, uint32_t bitrate)
{
	lin_usb_host_config_t host_configuration = {.byte_order = 0xEFU};
	lin_usb_bus_config_t bus_configuration = {0};
	lin_usb_mode_t mode = {0};
	int result;

	result = control_out(adapter, LIN_USB_BREQ_HOST_FORMAT, channel, &host_configuration,
			     sizeof(host_configuration));
	if (result != 0) {
		fprintf(stderr, "lindump: host format request failed: %s\n",
			libusb_strerror(result));
		return -1;
	}

	bus_configuration.baudrate = htole32(bitrate);
	bus_configuration.lin_version = LIN_USB_VERSION_2_2A;
	bus_configuration.flags = LIN_USB_FLAG_LISTEN_ONLY;
	result = control_out(adapter, LIN_USB_BREQ_BAUDRATE, channel, &bus_configuration,
			     sizeof(bus_configuration));
	if (result != 0) {
		fprintf(stderr, "lindump: bus configuration rejected: %s\n",
			libusb_strerror(result));
		return -1;
	}

	mode.mode = LIN_USB_MODE_START;
	result = control_out(adapter, LIN_USB_BREQ_MODE, channel, &mode, sizeof(mode));
	if (result != 0) {
		fprintf(stderr, "lindump: start rejected: %s\n", libusb_strerror(result));
		return -1;
	}

	return 0;
}

static void channel_stop(struct lin_adapter *adapter, uint8_t channel)
{
	lin_usb_mode_t mode = {.mode = LIN_USB_MODE_STOP};

	(void)control_out(adapter, LIN_USB_BREQ_MODE, channel, &mode, sizeof(mode));
}

static void print_device_information(struct lin_adapter *adapter, uint8_t channel)
{
	lin_usb_device_config_t configuration = {0};
	uint32_t software_version;

	if (control_in(adapter, LIN_USB_BREQ_DEVICE_CONFIG, channel, &configuration,
		       sizeof(configuration)) != 0) {
		return;
	}

	software_version = le32toh(configuration.sw_version);
	fprintf(stderr, "lindump: adapter firmware %u.%u.%u, %u LIN channel(s), monitor on lin%u\n",
		(software_version >> 16) & 0xFFU, (software_version >> 8) & 0xFFU,
		software_version & 0xFFU, configuration.icount + 1U, channel);
}

static void print_dropped_frames(struct lin_adapter *adapter, uint8_t channel)
{
	lin_usb_bus_state_t state = {0};

	if (control_in(adapter, LIN_USB_BREQ_BUS_STATE, channel, &state, sizeof(state)) == 0 &&
	    le16toh(state.dropped) != 0U) {
		fprintf(stderr, "lindump: %u frame(s) dropped by the adapter\n",
			le16toh(state.dropped));
	}
}

/* ------------------------------------------------------------------------- */
/* Output                                                                    */

static uint8_t protected_identifier(uint8_t identifier)
{
	uint8_t bit = identifier;
	uint8_t parity0 = ((bit >> 0) ^ (bit >> 1) ^ (bit >> 2) ^ (bit >> 4)) & 1U;
	uint8_t parity1 = ~((bit >> 1) ^ (bit >> 3) ^ (bit >> 4) ^ (bit >> 5)) & 1U;

	return (uint8_t)(identifier | (parity0 << 6) | (parity1 << 7));
}

static void print_timestamp(enum timestamp_format format, uint32_t device_milliseconds)
{
	static bool have_first;
	static uint32_t first_milliseconds;
	static uint32_t previous_milliseconds;
	uint32_t elapsed;

	switch (format) {
	case TIMESTAMP_ZERO:
		if (!have_first) {
			first_milliseconds = device_milliseconds;
			have_first = true;
		}
		elapsed = device_milliseconds - first_milliseconds;
		printf("(%04u.%03u)  ", elapsed / 1000U, elapsed % 1000U);
		break;

	case TIMESTAMP_DELTA:
		elapsed = have_first ? device_milliseconds - previous_milliseconds : 0U;
		have_first = true;
		previous_milliseconds = device_milliseconds;
		printf("(%03u.%03u)  ", elapsed / 1000U, elapsed % 1000U);
		break;

	case TIMESTAMP_ABSOLUTE: {
		struct timeval now;

		gettimeofday(&now, NULL);
		printf("(%010lld.%03ld)  ", (long long)now.tv_sec, (long)(now.tv_usec / 1000));
		break;
	}

	case TIMESTAMP_NONE:
	default:
		break;
	}
}

static void print_frame(const lin_usb_host_frame_t *frame, const struct program_options *options)
{
	bool received = (frame->flags & LIN_USB_FRAME_FLAG_SUBSCRIBER) != 0U;
	bool error = (frame->flags & LIN_USB_FRAME_FLAG_ERROR) != 0U;
	uint8_t identifier = frame->lin_id & LIN_IDENTIFIER_MASK;
	uint8_t length = frame->dlc > 8U ? 8U : frame->dlc;

	print_timestamp(options->timestamp_format, le32toh(frame->timestamp_ms));
	printf("lin%u  %s  ", frame->channel, received ? "RX" : "TX");

	if (frame->flags & LIN_USB_FRAME_FLAG_WAKEUP) {
		printf("--  WAKEUP\n");
		return;
	}

	printf("%02X", identifier);
	if (options->show_protected_identifier) {
		printf(" (PID %02X)", protected_identifier(identifier));
	}

	if (error && (frame->flags & LIN_USB_FRAME_FLAG_RESPONDED) == 0U) {
		printf("  [%u]  ERROR: no response\n", length);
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
		printf("  ERROR: checksum");
	} else if (frame->flags & LIN_USB_FRAME_FLAG_VALID) {
		printf("  %s", (frame->flags & LIN_USB_FRAME_FLAG_ENHANCED_CS) ? "enhanced"
									    : "classic");
	}

	if (frame->flags & LIN_USB_FRAME_FLAG_SLEEP) {
		printf("  SLEEP");
	}
	printf("\n");
}


/* ------------------------------------------------------------------------- */
/* Table mode (-T): one line per LIN ID, redrawn in place                    */

#define TABLE_REDRAW_INTERVAL_MILLISECONDS 100U
#define TABLE_HIGHLIGHT_MILLISECONDS       1000U
#define LIN_IDENTIFIER_COUNT               64U

#define TERMINAL_CLEAR_SCREEN  "\033[2J"
#define TERMINAL_CURSOR_HOME   "\033[H"
#define TERMINAL_CLEAR_TO_END  "\033[J"
#define TERMINAL_CLEAR_LINE    "\033[K"
#define TERMINAL_HIDE_CURSOR   "\033[?25l"
#define TERMINAL_SHOW_CURSOR   "\033[?25h"
#define TERMINAL_GREEN         "\033[1;32m"
#define TERMINAL_RED           "\033[1;31m"
#define TERMINAL_YELLOW        "\033[1;33m"
#define TERMINAL_RESET         "\033[0m"

struct table_row {
	bool seen;
	uint8_t length;
	uint8_t data[8];
	uint64_t byte_changed_at_milliseconds[8]; /* host time of the last change */
	uint32_t last_device_milliseconds;
	uint32_t period_milliseconds;
	unsigned long frame_count;
	unsigned long error_count;
	uint8_t last_flags;
};

struct table_state {
	struct table_row rows[LIN_IDENTIFIER_COUNT];
	unsigned long total_frames;
	unsigned long total_errors;
	unsigned long wakeup_count;
	bool bus_sleeping;
	uint64_t last_redraw_milliseconds;
};

static uint64_t host_milliseconds(void)
{
	struct timespec now;

	clock_gettime(CLOCK_MONOTONIC, &now);

	return (uint64_t)now.tv_sec * 1000U + (uint64_t)now.tv_nsec / 1000000U;
}

static void table_update(struct table_state *table, const lin_usb_host_frame_t *frame)
{
	uint8_t identifier = frame->lin_id & LIN_IDENTIFIER_MASK;
	struct table_row *row = &table->rows[identifier];
	uint32_t device_milliseconds = le32toh(frame->timestamp_ms);
	uint8_t length = frame->dlc > 8U ? 8U : frame->dlc;
	bool error = (frame->flags & LIN_USB_FRAME_FLAG_ERROR) != 0U;
	uint64_t now = host_milliseconds();

	table->total_frames++;

	if (frame->flags & LIN_USB_FRAME_FLAG_WAKEUP) {
		table->wakeup_count++;
		table->bus_sleeping = false;
		return;
	}

	if (row->seen) {
		row->period_milliseconds = device_milliseconds - row->last_device_milliseconds;
	}
	row->last_device_milliseconds = device_milliseconds;
	row->frame_count++;
	row->last_flags = frame->flags;

	if (error) {
		row->error_count++;
		table->total_errors++;
	}

	/* Keep the last good data of a slot that did not answer */
	if (!error || (frame->flags & LIN_USB_FRAME_FLAG_RESPONDED) != 0U) {
		for (uint8_t index = 0; index < length; index++) {
			if (!row->seen || index >= row->length || row->data[index] != frame->data[index]) {
				row->byte_changed_at_milliseconds[index] = row->seen ? now : 0U;
			}
			row->data[index] = frame->data[index];
		}
		row->length = length;
	}
	row->seen = true;

	if (frame->flags & LIN_USB_FRAME_FLAG_SLEEP) {
		table->bus_sleeping = true;
	} else if (identifier != LIN_MASTER_REQUEST) {
		table->bus_sleeping = false;
	}
}

static void table_draw(struct table_state *table, const struct program_options *options)
{
	uint64_t now = host_milliseconds();

	printf(TERMINAL_CURSOR_HOME);
	printf("lindump  lin%u  %u bit/s  frames %lu  errors %lu  wakeups %lu  bus %s" TERMINAL_CLEAR_LINE
	       "\n",
	       options->channel, options->bitrate, table->total_frames, table->total_errors,
	       table->wakeup_count, table->bus_sleeping ? "SLEEP" : "awake");
	printf(TERMINAL_CLEAR_LINE "\n");
	printf("  ID  PID  LEN  DATA                      CHECKSUM  PERIOD     COUNT  ERRORS  STATE"
	       TERMINAL_CLEAR_LINE "\n");

	for (uint8_t identifier = 0; identifier < LIN_IDENTIFIER_COUNT; identifier++) {
		const struct table_row *row = &table->rows[identifier];
		bool error = (row->last_flags & LIN_USB_FRAME_FLAG_ERROR) != 0U;
		bool responded = (row->last_flags & LIN_USB_FRAME_FLAG_RESPONDED) != 0U;

		if (!row->seen) {
			continue;
		}

		printf("  %02X   %02X  [%u]  ", identifier, protected_identifier(identifier),
		       row->length);

		for (uint8_t index = 0; index < 8U; index++) {
			if (index >= row->length) {
				printf("   ");
			} else if (row->byte_changed_at_milliseconds[index] != 0U &&
				   now - row->byte_changed_at_milliseconds[index] <
					   TABLE_HIGHLIGHT_MILLISECONDS) {
				printf(TERMINAL_GREEN "%02X" TERMINAL_RESET " ", row->data[index]);
			} else {
				printf("%02X ", row->data[index]);
			}
		}

		printf(" %-8s  %4u ms  %8lu  %6lu  ",
		       error ? "-" :
		       (row->last_flags & LIN_USB_FRAME_FLAG_ENHANCED_CS) ? "enhanced" : "classic",
		       row->period_milliseconds, row->frame_count, row->error_count);

		if (error && !responded) {
			printf(TERMINAL_RED "no response" TERMINAL_RESET);
		} else if (error) {
			printf(TERMINAL_RED "checksum" TERMINAL_RESET);
		} else if (row->last_flags & LIN_USB_FRAME_FLAG_SLEEP) {
			printf(TERMINAL_YELLOW "SLEEP" TERMINAL_RESET);
		} else {
			printf("ok");
		}
		printf(TERMINAL_CLEAR_LINE "\n");
	}

	printf(TERMINAL_CLEAR_LINE "\nCtrl+C to exit" TERMINAL_CLEAR_TO_END);
	fflush(stdout);
	table->last_redraw_milliseconds = now;
}

/* ------------------------------------------------------------------------- */

static bool parse_options(int argument_count, char **arguments, struct program_options *options)
{
	int option;

	*options = (struct program_options){
		.bitrate = 19200U,
		.timestamp_format = TIMESTAMP_ZERO,
	};

	while ((option = getopt(argument_count, arguments, "la:c:b:t:xen:Th")) != -1) {
		switch (option) {
		case 'l':
			options->list_adapters = true;
			break;
		case 'a':
			options->adapter_index = (unsigned int)strtoul(optarg, NULL, 0);
			break;
		case 'c':
			options->channel = (uint8_t)strtoul(optarg, NULL, 0);
			break;
		case 'b':
			options->bitrate = (uint32_t)strtoul(optarg, NULL, 0);
			break;
		case 't':
			switch (optarg[0]) {
			case 'z':
				options->timestamp_format = TIMESTAMP_ZERO;
				break;
			case 'd':
				options->timestamp_format = TIMESTAMP_DELTA;
				break;
			case 'a':
				options->timestamp_format = TIMESTAMP_ABSOLUTE;
				break;
			case 'n':
				options->timestamp_format = TIMESTAMP_NONE;
				break;
			default:
				return false;
			}
			break;
		case 'x':
			options->show_protected_identifier = true;
			break;
		case 'e':
			options->errors_only = true;
			break;
		case 'n':
			options->frame_count_limit = strtoul(optarg, NULL, 0);
			break;
		case 'T':
			options->table_mode = true;
			break;
		default:
			return false;
		}
	}

	if (options->bitrate < 1000U || options->bitrate > 20000U) {
		fprintf(stderr, "lindump: bitrate must be 1000..20000 bit/s\n");
		return false;
	}

	return true;
}

int main(int argument_count, char **arguments)
{
	struct program_options options;
	struct lin_adapter adapter = {0};
	static struct table_state table;
	unsigned long frames_shown = 0;
	int exit_code = EXIT_FAILURE;

	if (!parse_options(argument_count, arguments, &options)) {
		print_usage(arguments[0]);
		return EXIT_FAILURE;
	}

	if (libusb_init(&adapter.context) != 0) {
		fprintf(stderr, "lindump: libusb initialisation failed\n");
		return EXIT_FAILURE;
	}

	if (options.list_adapters) {
		libusb_device **device_list = NULL;
		ssize_t device_count = libusb_get_device_list(adapter.context, &device_list);

		if (device_count >= 0) {
			(void)find_adapter(device_list, device_count, true, 0);
			libusb_free_device_list(device_list, 1);
		}
		libusb_exit(adapter.context);
		return EXIT_SUCCESS;
	}

	signal(SIGINT, handle_stop_signal);
	signal(SIGTERM, handle_stop_signal);

	if (adapter_open(&adapter, options.adapter_index) != 0 ||
	    channel_start_monitor(&adapter, options.channel, options.bitrate) != 0) {
		goto cleanup;
	}

	if (options.table_mode) {
		printf(TERMINAL_HIDE_CURSOR TERMINAL_CLEAR_SCREEN);
		table_draw(&table, &options);
	} else {
		print_device_information(&adapter, options.channel);
		setvbuf(stdout, NULL, _IOLBF, 0);
	}

	while (!stop_requested) {
		lin_usb_host_frame_t frame;
		int transferred = 0;
		int result = libusb_bulk_transfer(adapter.handle, adapter.endpoint_in,
						  (unsigned char *)&frame, sizeof(frame),
						  &transferred, BULK_READ_TIMEOUT_MILLISECONDS);

		if (options.table_mode && host_milliseconds() - table.last_redraw_milliseconds >=
						  TABLE_REDRAW_INTERVAL_MILLISECONDS) {
			table_draw(&table, &options);
		}
		if (result == LIBUSB_ERROR_TIMEOUT || result == LIBUSB_ERROR_INTERRUPTED) {
			continue;
		}
		if (result != 0) {
			fprintf(stderr, "lindump: read failed: %s\n", libusb_strerror(result));
			goto cleanup;
		}
		if (transferred != (int)sizeof(frame) ||
		    le32toh(frame.echo_id) != LIN_USB_ECHO_ID_RX ||
		    frame.channel != options.channel) {
			continue;
		}
		if (options.table_mode) {
			table_update(&table, &frame);
			continue;
		}
		if (options.errors_only && (frame.flags & LIN_USB_FRAME_FLAG_ERROR) == 0U) {
			continue;
		}

		print_frame(&frame, &options);
		frames_shown++;
		if (options.frame_count_limit != 0U && frames_shown >= options.frame_count_limit) {
			break;
		}
	}

	exit_code = EXIT_SUCCESS;

cleanup:
	if (options.table_mode && adapter.interface_claimed) {
		table_draw(&table, &options);
		printf(TERMINAL_SHOW_CURSOR "\n");
	}
	if (adapter.interface_claimed) {
		print_dropped_frames(&adapter, options.channel);
		channel_stop(&adapter, options.channel);
	}
	adapter_close(&adapter);
	libusb_exit(adapter.context);

	return exit_code;
}
