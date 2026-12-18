/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 Oleksii Mamontov <mamontov1@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 *
 * linsend - send LIN frames, in the spirit of cansend.
 *
 * Frame syntax (identifier and data in hex, like cansend):
 *   11#0102AABB      publish: the adapter sends header 0x11 and the data
 *   11#01.02.AA.BB   the same, dots are allowed between the bytes
 *   30#R8            request: the adapter sends header 0x30 and reads
 *                    8 bytes of response from a slave
 *
 * Commander (default): the adapter is the LIN master. The frames become a
 * schedule table, one slot per frame, sent once (or -n times every -p ms).
 *
 * Responder (-s): the adapter is a LIN slave and answers the headers of the
 * given identifiers with the given data until Ctrl+C.
 *
 * The lin_usb adapter has no one-shot send request: linsend uploads a
 * schedule table, starts it and stops it after the expected frames.
 */

#include <endian.h>
#include <getopt.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lin_usb_host.h"

#define MAXIMUM_FRAMES                 8U
#define READ_TIMEOUT_MILLISECONDS      100U
#define DEFAULT_SLOT_PERIOD_MILLISECONDS 20U
/* Period of the last slot of a one-shot table: linsend stops long before it */
#define ONE_SHOT_LAST_SLOT_MILLISECONDS  60000U
#define DEFAULT_ANSWER_TIMEOUT_MILLISECONDS 1000U

struct program_options {
	bool list_adapters;
	unsigned int adapter_index;
	uint8_t channel;
	uint32_t bitrate;
	uint8_t lin_version;
	unsigned int period_milliseconds; /* 0: send once */
	unsigned long cycle_count;        /* 0 with a period: until Ctrl+C */
	bool responder_mode;
	bool show_protected_identifier;
	lin_usb_schedule_entry_t frames[MAXIMUM_FRAMES];
	unsigned int frame_count;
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
		"Usage: %s [options] FRAME [FRAME ...]\n"
		"\n"
		"Send LIN frames (up to %u). FRAME is ID#DATA or ID#Rlength, in hex:\n"
		"  11#0102AABB     publish header 0x11 with data 01 02 AA BB\n"
		"  11#01.02.AA.BB  the same\n"
		"  30#R8           send header 0x30 and read 8 bytes of slave response\n"
		"\n"
		"Options:\n"
		"  -l          list the connected LIN adapters and exit\n"
		"  -a INDEX    adapter index from -l (default 0)\n"
		"  -c CHANNEL  LIN channel of the adapter (default 0)\n"
		"  -b BITRATE  bus bitrate in bit/s (default 19200)\n"
		"  -L VERSION  LIN version: 2 = LIN 2.x enhanced checksum (default),\n"
		"              1 = LIN 1.3 classic checksum\n"
		"  -p PERIOD   repeat: slot period in ms (each frame every PERIOD * frames)\n"
		"  -n COUNT    with -p: number of schedule cycles (default: until Ctrl+C)\n"
		"  -s          responder (slave): answer the headers of the given\n"
		"              ID#DATA frames until Ctrl+C\n"
		"  -x          also show the protected identifier (PID)\n"
		"  -h          this help\n"
		"\n"
		"Examples:\n"
		"  %s 11#0102AABB              send one frame as master\n"
		"  %s 30#R8                    read the response of a slave to header 0x30\n"
		"  %s -p 50 11#01 12#0203      send 0x11 and 0x12 every 100 ms until Ctrl+C\n"
		"  %s -s 30#1122334455667788   act as slave, answer header 0x30\n"
		"\n"
		"The adapter serves one program at a time: run linsend on an adapter\n"
		"that is not used by CANgaroo or lindump.\n",
		program_name, MAXIMUM_FRAMES, program_name, program_name, program_name,
		program_name);
}

static int hex_digit_value(char character)
{
	if (character >= '0' && character <= '9') {
		return character - '0';
	}
	if (character >= 'a' && character <= 'f') {
		return character - 'a' + 10;
	}
	if (character >= 'A' && character <= 'F') {
		return character - 'A' + 10;
	}

	return -1;
}

/* Parse "ID#DATA" or "ID#Rlength" into a schedule entry */
static bool parse_frame(const char *text, lin_usb_schedule_entry_t *entry)
{
	char *end = NULL;
	unsigned long identifier = strtoul(text, &end, 16);
	const char *position;

	memset(entry, 0, sizeof(*entry));

	if (end == text || *end != '#' || identifier > LIN_IDENTIFIER_MASK) {
		fprintf(stderr, "linsend: bad frame '%s': identifier must be 00..3F\n", text);
		return false;
	}
	entry->lin_id = (uint8_t)identifier;
	position = end + 1;

	if (*position == 'R' || *position == 'r') {
		unsigned long length = strtoul(position + 1, &end, 10);

		if (end == position + 1 || *end != '\0' || length < 1U || length > 8U) {
			fprintf(stderr, "linsend: bad frame '%s': use ID#R1 .. ID#R8\n", text);
			return false;
		}
		entry->direction = 1U; /* subscribe: read the slave response */
		entry->dlc = (uint8_t)length;
		return true;
	}

	while (*position != '\0') {
		int high;
		int low;

		if (*position == '.') {
			position++;
			continue;
		}

		high = hex_digit_value(position[0]);
		low = high < 0 ? -1 : hex_digit_value(position[1]);
		if (high < 0 || low < 0 || entry->dlc >= 8U) {
			fprintf(stderr, "linsend: bad frame '%s': data is 1..8 hex bytes\n", text);
			return false;
		}
		entry->data[entry->dlc++] = (uint8_t)((high << 4) | low);
		position += 2;
	}

	if (entry->dlc == 0U) {
		fprintf(stderr, "linsend: bad frame '%s': data is 1..8 hex bytes\n", text);
		return false;
	}
	entry->direction = 0U; /* publish */

	return true;
}

static bool parse_options(int argument_count, char **arguments, struct program_options *options)
{
	int option;

	memset(options, 0, sizeof(*options));
	options->bitrate = 19200U;
	options->lin_version = LIN_USB_VERSION_2_2A;

	while ((option = getopt(argument_count, arguments, "la:c:b:L:p:n:sxh")) != -1) {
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
			if (options->bitrate < 1000U || options->bitrate > 20000U) {
				fprintf(stderr, "linsend: bitrate must be 1000..20000 bit/s\n");
				return false;
			}
			break;
		case 'L':
			if (strcmp(optarg, "1") == 0 || strcmp(optarg, "1.3") == 0) {
				options->lin_version = LIN_USB_VERSION_1_3;
			} else if (strcmp(optarg, "2") == 0 || strncmp(optarg, "2.", 2) == 0) {
				options->lin_version = LIN_USB_VERSION_2_2A;
			} else {
				fprintf(stderr, "linsend: LIN version must be 1 or 2\n");
				return false;
			}
			break;
		case 'p':
			options->period_milliseconds = (unsigned int)strtoul(optarg, NULL, 0);
			if (options->period_milliseconds < 5U ||
			    options->period_milliseconds > 65535U) {
				fprintf(stderr, "linsend: period must be 5..65535 ms\n");
				return false;
			}
			break;
		case 'n':
			options->cycle_count = strtoul(optarg, NULL, 0);
			break;
		case 's':
			options->responder_mode = true;
			break;
		case 'x':
			options->show_protected_identifier = true;
			break;
		default:
			return false;
		}
	}

	if (options->list_adapters) {
		return true;
	}

	if (optind >= argument_count) {
		return false;
	}

	for (int index = optind; index < argument_count; index++) {
		if (options->frame_count >= MAXIMUM_FRAMES) {
			fprintf(stderr, "linsend: at most %u frames\n", MAXIMUM_FRAMES);
			return false;
		}
		if (!parse_frame(arguments[index], &options->frames[options->frame_count])) {
			return false;
		}
		if (options->responder_mode &&
		    options->frames[options->frame_count].direction != 0U) {
			fprintf(stderr, "linsend: -s needs ID#DATA frames (the answers)\n");
			return false;
		}
		options->frame_count++;
	}

	return true;
}

/* Upload the frames as slots of table 0 */
static int upload_frames(struct lin_adapter *adapter, const struct program_options *options)
{
	for (unsigned int index = 0; index < options->frame_count; index++) {
		lin_usb_schedule_entry_t entry = options->frames[index];
		uint16_t period;

		if (options->responder_mode) {
			period = 0U; /* not used by a slave */
		} else if (options->period_milliseconds != 0U) {
			period = (uint16_t)options->period_milliseconds;
		} else if (index + 1U < options->frame_count) {
			period = DEFAULT_SLOT_PERIOD_MILLISECONDS;
		} else {
			period = ONE_SHOT_LAST_SLOT_MILLISECONDS;
		}

		entry.period_ms = htole16(period);
		entry.table_id = 0U;
		if (lin_channel_set_entry(adapter, options->channel, (uint8_t)index, &entry,
					  "linsend") != 0) {
			return -1;
		}
	}

	return 0;
}

/* Is this report one of our frames (and not other traffic on the bus)? */
static bool is_own_frame(const struct program_options *options, const lin_usb_host_frame_t *frame)
{
	uint8_t identifier = frame->lin_id & LIN_IDENTIFIER_MASK;

	if (frame->flags & LIN_USB_FRAME_FLAG_WAKEUP) {
		return false;
	}

	for (unsigned int index = 0; index < options->frame_count; index++) {
		if (options->frames[index].lin_id == identifier) {
			return true;
		}
	}

	return false;
}

int main(int argument_count, char **arguments)
{
	struct program_options options;
	struct lin_adapter adapter;
	unsigned long frames_expected;
	unsigned long frames_reported = 0;
	unsigned long errors_reported = 0;
	unsigned int quiet_milliseconds = 0;
	int exit_code = EXIT_FAILURE;

	if (!parse_options(argument_count, arguments, &options)) {
		print_usage(arguments[0]);
		return EXIT_FAILURE;
	}

	if (lin_adapter_initialize(&adapter, "linsend") != 0) {
		return EXIT_FAILURE;
	}

	if (options.list_adapters) {
		(void)lin_adapter_list(&adapter);
		lin_adapter_close(&adapter);
		return EXIT_SUCCESS;
	}

	/* 0 = no limit (responder, or a period without -n) */
	if (options.responder_mode) {
		frames_expected = 0U;
	} else if (options.period_milliseconds == 0U) {
		frames_expected = options.frame_count;
	} else {
		frames_expected = options.cycle_count * options.frame_count;
	}

	signal(SIGINT, handle_stop_signal);
	signal(SIGTERM, handle_stop_signal);
	setvbuf(stdout, NULL, _IOLBF, 0);

	if (lin_adapter_open(&adapter, options.adapter_index, "linsend") != 0 ||
	    lin_channel_configure(&adapter, options.channel, options.bitrate, options.lin_version,
				  options.responder_mode ? LIN_CHANNEL_ROLE_RESPONDER
							 : LIN_CHANNEL_ROLE_COMMANDER,
				  "linsend") != 0 ||
	    upload_frames(&adapter, &options) != 0 ||
	    lin_channel_start(&adapter, options.channel, (uint8_t)options.frame_count,
			      "linsend") != 0) {
		goto cleanup;
	}

	if (options.responder_mode) {
		fprintf(stderr, "linsend: responder on lin%u, Ctrl+C to stop\n", options.channel);
	}

	while (!stop_requested) {
		lin_usb_host_frame_t frame;
		int result = lin_channel_read_frame(&adapter, options.channel, &frame,
						    READ_TIMEOUT_MILLISECONDS);

		if (result < 0) {
			fprintf(stderr, "linsend: read failed: %s\n", libusb_strerror(result));
			goto cleanup;
		}

		if (result == 0) {
			/* One-shot: give up when the adapter reports nothing */
			quiet_milliseconds += READ_TIMEOUT_MILLISECONDS;
			if (options.period_milliseconds == 0U && !options.responder_mode &&
			    quiet_milliseconds >= DEFAULT_ANSWER_TIMEOUT_MILLISECONDS) {
				fprintf(stderr, "linsend: no report from the adapter (bus powered?)\n");
				goto cleanup;
			}
			continue;
		}

		if (!is_own_frame(&options, &frame)) {
			continue;
		}

		quiet_milliseconds = 0;
		lin_print_frame(&frame, options.show_protected_identifier);
		printf("\n");

		frames_reported++;
		if (frame.flags & LIN_USB_FRAME_FLAG_ERROR) {
			errors_reported++;
		}
		if (frames_expected != 0U && frames_reported >= frames_expected) {
			break;
		}
	}

	exit_code = errors_reported == 0U ? EXIT_SUCCESS : EXIT_FAILURE;

cleanup:
	if (adapter.interface_claimed) {
		lin_channel_stop(&adapter, options.channel);
	}
	lin_adapter_close(&adapter);

	return exit_code;
}
