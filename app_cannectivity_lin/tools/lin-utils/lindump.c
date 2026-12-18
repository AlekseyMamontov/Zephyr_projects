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
	print_timestamp(options->timestamp_format, le32toh(frame->timestamp_ms));
	lin_print_frame(frame, options->show_protected_identifier);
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

		printf("  %02X   %02X  [%u]  ", identifier, lin_protected_identifier(identifier),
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
	struct lin_adapter adapter;
	static struct table_state table;
	unsigned long frames_shown = 0;
	int exit_code = EXIT_FAILURE;

	if (!parse_options(argument_count, arguments, &options)) {
		print_usage(arguments[0]);
		return EXIT_FAILURE;
	}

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
		printf(TERMINAL_HIDE_CURSOR TERMINAL_CLEAR_SCREEN);
		table_draw(&table, &options);
	} else {
		print_device_information(&adapter, options.channel);
		setvbuf(stdout, NULL, _IOLBF, 0);
	}

	while (!stop_requested) {
		lin_usb_host_frame_t frame;
		int result = lin_channel_read_frame(&adapter, options.channel, &frame,
						    BULK_READ_TIMEOUT_MILLISECONDS);

		if (options.table_mode && host_milliseconds() - table.last_redraw_milliseconds >=
						  TABLE_REDRAW_INTERVAL_MILLISECONDS) {
			table_draw(&table, &options);
		}
		if (result < 0) {
			fprintf(stderr, "lindump: read failed: %s\n", libusb_strerror(result));
			goto cleanup;
		}
		if (result == 0) {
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
		lin_channel_stop(&adapter, options.channel);
	}
	lin_adapter_close(&adapter);

	return exit_code;
}
