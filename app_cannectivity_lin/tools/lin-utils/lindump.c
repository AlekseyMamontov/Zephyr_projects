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

/* A frame that answered correctly, but with another length than in the LDF */
static bool length_differs_from_ldf(uint8_t identifier, uint8_t length, uint8_t flags)
{
	const struct ldf_frame *description = ldf_frame_of(identifier);

	return description != NULL && (flags & LIN_USB_FRAME_FLAG_ERROR) == 0U &&
	       (flags & LIN_USB_FRAME_FLAG_WAKEUP) == 0U && length != description->length;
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
		if (length_differs_from_ldf(identifier, frame->dlc, frame->flags)) {
			printf("  LENGTH: LDF %u", description->length);
		}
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
	printf("  ID  PID  %sLEN  DATA                      CHECKSUM  PERIOD     COUNT  ERRORS  STATE"
	       TERMINAL_CLEAR_LINE "\n", ldf_loaded ? "NAME            " : "");

	for (uint8_t identifier = 0; identifier < LIN_IDENTIFIER_COUNT; identifier++) {
		const struct table_row *row = &table->rows[identifier];
		bool error = (row->last_flags & LIN_USB_FRAME_FLAG_ERROR) != 0U;
		bool responded = (row->last_flags & LIN_USB_FRAME_FLAG_RESPONDED) != 0U;

		const struct ldf_frame *description = ldf_frame_of(identifier);

		/* With an LDF its frames are listed before they are seen */
		if (!row->seen && description == NULL) {
			continue;
		}

		printf("  %02X   %02X  ", identifier, lin_protected_identifier(identifier));
		if (ldf_loaded) {
			printf("%-14.14s  ", description != NULL ? description->name : "?");
		}
		if (!row->seen) {
			printf("[%u]  %-24s %-8s  %4s     %8u  %6u  not seen" TERMINAL_CLEAR_LINE "\n",
			       description->length, "", "-", "-", 0U, 0U);
			continue;
		}
		printf("[%u]  ", row->length);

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
		} else if (length_differs_from_ldf(identifier, row->length, row->last_flags)) {
			printf(TERMINAL_YELLOW "length, LDF %u" TERMINAL_RESET, description->length);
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
		if (options.capture_path != NULL) {
			ldf_capture_add(&bus_capture, &frame);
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
