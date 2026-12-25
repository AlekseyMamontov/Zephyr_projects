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
 * Build:  cmake -B build && cmake --build build   (in tools/lin-utils, needs libusb-1.0)
 * Run:    ./build/lindump -l   (list adapters)
 *         ./build/lindump      (first adapter, channel 0, 19200 bit/s)
 *         ./build/lindump -T   (table: one line per LIN ID, changes in green)
 *         ./build/lindump -T -f test.ldf   (with frame names from an LDF file)
 *         ./build/lindump -T -w capture.ldf  (write a draft LDF of the bus on exit)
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

#include "frame_table.h"
#include "ldf_parser.h"
#include "ldf_writer.h"
#include "lin_usb_host.h"

#define BULK_READ_TIMEOUT_MILLISECONDS 100U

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
	bool bitrate_given;   /* -b given: overrides LIN_speed of the LDF */
	const char *ldf_path; /* -f */
	const char *capture_path; /* -w */
};

/* The LDF of -f (large, so not on the stack) */
static struct ldf_file ldf_description;
static bool ldf_loaded;

/* Frames collected for -w */
static struct ldf_capture bus_capture;

/* The LDF description of a frame, NULL without -f or for an unknown identifier */
static const struct ldf_frame *ldf_frame_of(uint8_t identifier)
{
	return ldf_loaded ? ldf_find_frame_by_identifier(&ldf_description, identifier) : NULL;
}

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
		"  -f FILE     LIN description file (LDF): frame names, expected lengths,\n"
		"              bitrate from LIN_speed unless -b is given\n"
		"  -w FILE     on exit write a draft LDF of what was seen on the bus\n"
		"              (identifiers, lengths, data, schedule; check it before use)\n"
		"  -h          this help\n"
		"\n"
		"Output: (time)  linN  RX|TX  ID  [length]  data  checksum/flags\n",
		program_name);
}

static void print_device_information(struct lin_adapter *adapter, uint8_t channel)
{
	lin_usb_device_config_t configuration = {0};
	uint32_t software_version;

	if (lin_adapter_control_in(adapter, LIN_USB_BREQ_DEVICE_CONFIG, channel, &configuration,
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

	if (lin_adapter_control_in(adapter, LIN_USB_BREQ_BUS_STATE, channel, &state,
				   sizeof(state)) == 0 &&
	    le16toh(state.dropped) != 0U) {
		fprintf(stderr, "lindump: %u frame(s) dropped by the adapter\n",
			le16toh(state.dropped));
	}
}

/* ------------------------------------------------------------------------- */
/* Output                                                                    */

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
	uint8_t identifier = frame->lin_id & LIN_IDENTIFIER_MASK;
	const struct ldf_frame *description = ldf_frame_of(identifier);

	print_timestamp(options->timestamp_format, le32toh(frame->timestamp_ms));
	lin_print_frame(frame, options->show_protected_identifier);
	if (description != NULL && (frame->flags & LIN_USB_FRAME_FLAG_WAKEUP) == 0U) {
		printf("  %s", description->name);
		if (frame_length_differs(description, frame->dlc, frame->flags)) {
			printf("  LENGTH: LDF %u", description->length);
		}
	}
	printf("\n");
}

/* ------------------------------------------------------------------------- */

static bool parse_options(int argument_count, char **arguments, struct program_options *options)
{
	int option;

	*options = (struct program_options){
		.bitrate = 19200U,
		.timestamp_format = TIMESTAMP_ZERO,
	};

	while ((option = getopt(argument_count, arguments, "la:c:b:t:xen:Tf:w:h")) != -1) {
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
			options->bitrate_given = true;
			break;
		case 'f':
			options->ldf_path = optarg;
			break;
		case 'w':
			options->capture_path = optarg;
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

	if (options->ldf_path != NULL) {
		char error_text[160];

		if (ldf_load(options->ldf_path, &ldf_description, error_text, sizeof(error_text)) !=
		    0) {
			fprintf(stderr, "lindump: %s: %s\n", options->ldf_path, error_text);
			return false;
		}
		ldf_loaded = true;
		if (!options->bitrate_given && ldf_description.bitrate != 0U) {
			options->bitrate = ldf_description.bitrate;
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
	struct lin_adapter adapter;
	static struct frame_table table;
	struct frame_table_view view;
	unsigned long frames_shown = 0;
	int exit_code = EXIT_FAILURE;

	if (!parse_options(argument_count, arguments, &options)) {
		print_usage(arguments[0]);
		return EXIT_FAILURE;
	}

	view = (struct frame_table_view){
		.title = "lindump",
		.channel = options.channel,
		.bitrate = options.bitrate,
		.ldf = ldf_loaded ? &ldf_description : NULL,
	};

	if (lin_adapter_initialize(&adapter, "lindump") != 0) {
		return EXIT_FAILURE;
	}

	if (options.list_adapters) {
		(void)lin_adapter_list(&adapter);
		lin_adapter_close(&adapter);
		return EXIT_SUCCESS;
	}

	signal(SIGINT, handle_stop_signal);
	signal(SIGTERM, handle_stop_signal);

	if (lin_adapter_open(&adapter, options.adapter_index, "lindump") != 0 ||
	    lin_channel_configure(&adapter, options.channel, options.bitrate, LIN_USB_VERSION_2_2A,
				  LIN_CHANNEL_ROLE_MONITOR, "lindump") != 0 ||
	    lin_channel_start(&adapter, options.channel, 0U, "lindump") != 0) {
		goto cleanup;
	}

	if (options.table_mode) {
		frame_table_open(&table, &view);
	} else {
		print_device_information(&adapter, options.channel);
		setvbuf(stdout, NULL, _IOLBF, 0);
	}

	while (!stop_requested) {
		lin_usb_host_frame_t frame;
		int result = lin_channel_read_frame(&adapter, options.channel, &frame,
						    BULK_READ_TIMEOUT_MILLISECONDS);

		if (options.table_mode) {
			frame_table_redraw(&table, &view);
		}
		if (result < 0) {
			frame_table_close(&table, &view);
			fprintf(stderr, "lindump: read failed: %s\n", libusb_strerror(result));
			goto cleanup;
		}
		if (result == 0) {
			continue;
		}
		if (options.capture_path != NULL) {
			ldf_capture_add(&bus_capture, &frame);
		}
		if (options.table_mode) {
			frame_table_update(&table, &frame);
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
	frame_table_close(&table, &view);
	if (adapter.interface_claimed) {
		print_dropped_frames(&adapter, options.channel);
		lin_channel_stop(&adapter, options.channel);
	}
	if (adapter.interface_claimed && options.capture_path != NULL) {
		char summary_text[128];
		char error_text[128];

		if (ldf_capture_write(&bus_capture, options.capture_path, options.bitrate, summary_text,
				      sizeof(summary_text), error_text, sizeof(error_text)) == 0) {
			fprintf(stderr, "lindump: wrote %s: %s\n", options.capture_path, summary_text);
			fprintf(stderr, "lindump: check it with: lininfo %s\n", options.capture_path);
		} else {
			fprintf(stderr, "lindump: %s: %s\n", options.capture_path, error_text);
			exit_code = EXIT_FAILURE;
		}
	}
	lin_adapter_close(&adapter);

	return exit_code;
}
