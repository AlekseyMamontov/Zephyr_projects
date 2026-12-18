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
 *   11#0102@20       any frame with @DELAY: its slot lasts DELAY ms
 *
 * Commander (default): the adapter is the LIN master. The frames become a
 * schedule table, one slot per frame. Without -p and @DELAY the table is
 * sent once; with them it repeats (-n cycles, or until Ctrl+C).
 *
 * Responder (-s): the adapter is a LIN slave and answers the headers of the
 * given identifiers with the given data until Ctrl+C.
 *
 * From an LDF file (-f): -S TABLE runs a schedule table as master (frames of
 * the master with their initial signal values, frames of the slaves as
 * requests), -N NODE answers the frames of a slave node.
 *
 * The lin_usb adapter has no one-shot send request: linsend uploads a
 * schedule table, starts it and stops it after the expected frames.
 */

#include <endian.h>
#include <getopt.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ldf_parser.h"
#include "lin_usb_host.h"

#define MAXIMUM_FRAMES                 16U /* slots of one schedule table in the firmware */
#define READ_TIMEOUT_MILLISECONDS      100U
#define DEFAULT_SLOT_PERIOD_MILLISECONDS 20U
/* Period of the last slot of a one-shot table: linsend stops long before it */
#define ONE_SHOT_LAST_SLOT_MILLISECONDS  60000U
#define DEFAULT_ANSWER_TIMEOUT_MILLISECONDS 1000U
#define MINIMUM_SLOT_MILLISECONDS      5U
#define MAXIMUM_SLOT_MILLISECONDS      65535U

struct program_options {
	bool list_adapters;
	unsigned int adapter_index;
	uint8_t channel;
	uint32_t bitrate;
	uint8_t lin_version;
	unsigned int period_milliseconds; /* -p, slot length of frames without @DELAY */
	bool repeat_mode;                 /* -p or an @DELAY given: the table repeats */
	unsigned long cycle_count;        /* 0 with a period: until Ctrl+C */
	bool responder_mode;
	bool show_protected_identifier;
	lin_usb_schedule_entry_t frames[MAXIMUM_FRAMES];
	uint16_t slot_milliseconds[MAXIMUM_FRAMES]; /* @DELAY of the frame, 0 = not given */
	unsigned int frame_count;
	bool bitrate_given;               /* -b given: overrides LIN_speed of the LDF */
	bool lin_version_given;           /* -L given: overrides the LDF protocol version */
	const char *ldf_path;             /* -f */
	const char *schedule_table_name;  /* -S */
	const char *node_name;            /* -N */
};

/* The LDF of -f (large, so not on the stack) */
static struct ldf_file ldf_description;
static bool ldf_loaded;

/* An option error was already explained: no full usage text after it */
static bool error_reported;

static void report_error(const char *format, ...)
{
	va_list arguments;

	fprintf(stderr, "linsend: ");
	va_start(arguments, format);
	vfprintf(stderr, format, arguments);
	va_end(arguments);
	error_reported = true;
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
		"Usage: %s [options] FRAME [FRAME ...]\n"
		"\n"
		"Send LIN frames (up to %u). FRAME is ID#DATA or ID#Rlength, in hex:\n"
		"  11#0102AABB     publish header 0x11 with data 01 02 AA BB\n"
		"  11#01.02.AA.BB  the same\n"
		"  30#R8           send header 0x30 and read 8 bytes of slave response\n"
		"  11#0102@20      add @DELAY: the slot of this frame lasts DELAY ms\n"
		"                  (5..65535), the table then repeats\n"
		"\n"
		"Options:\n"
		"  -l          list the connected LIN adapters and exit\n"
		"  -a INDEX    adapter index from -l (default 0)\n"
		"  -c CHANNEL  LIN channel of the adapter (default 0)\n"
		"  -b BITRATE  bus bitrate in bit/s (default 19200)\n"
		"  -L VERSION  LIN version: 2 = LIN 2.x enhanced checksum (default),\n"
		"              1 = LIN 1.3 classic checksum\n"
		"  -p PERIOD   repeat; slot length in ms of the frames without @DELAY\n"
		"              (default 20 when only some frames have @DELAY)\n"
		"  -n COUNT    when repeating: number of schedule cycles (default: until Ctrl+C)\n"
		"  -s          responder (slave): answer the headers of the given\n"
		"              ID#DATA frames until Ctrl+C\n"
		"  -f FILE     LIN description file (LDF); bitrate and LIN version\n"
		"              are taken from it unless -b / -L are given\n"
		"  -S TABLE    with -f: run this schedule table as master\n"
		"  -N NODE     with -f: act as this slave node, answer its frames\n"
		"  -x          also show the protected identifier (PID)\n"
		"  -h          this help\n"
		"\n"
		"Examples:\n"
		"  %s 11#0102AABB              send one frame as master\n"
		"  %s 30#R8                    read the response of a slave to header 0x30\n"
		"  %s -p 50 11#01 12#0203      send 0x11 and 0x12 every 100 ms until Ctrl+C\n"
		"  %s 11#01@10 12#0203@20 30#R8@10   table of 40 ms, own slot lengths\n"
		"  %s -s 30#1122334455667788   act as slave, answer header 0x30\n"
		"  %s -f test.ldf -S Normal     run schedule table Normal of the LDF\n"
		"  %s -f test.ldf -N Slave1     answer the frames of node Slave1\n"
		"\n"
		"The adapter serves one program at a time: run linsend on an adapter\n"
		"that is not used by CANgaroo or lindump.\n",
		program_name, MAXIMUM_FRAMES, program_name, program_name, program_name,
		program_name, program_name, program_name, program_name);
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

/* Parse "@DELAY" at the end of a frame, 0 when there is none */
static bool parse_slot_delay(const char *argument, char *frame_text, size_t frame_text_size,
			     uint16_t *slot_milliseconds)
{
	const char *at_sign = strchr(argument, '@');
	size_t frame_length = at_sign != NULL ? (size_t)(at_sign - argument) : strlen(argument);
	char *end = NULL;
	unsigned long delay;

	*slot_milliseconds = 0U;
	if (frame_length >= frame_text_size) {
		report_error("frame '%s' is too long\n", argument);
		return false;
	}
	memcpy(frame_text, argument, frame_length);
	frame_text[frame_length] = '\0';

	if (at_sign == NULL) {
		return true;
	}

	delay = strtoul(at_sign + 1, &end, 10);
	if (end == at_sign + 1 || *end != '\0' || delay < MINIMUM_SLOT_MILLISECONDS ||
	    delay > MAXIMUM_SLOT_MILLISECONDS) {
		report_error("bad delay in '%s': use @5 .. @65535 (ms)\n", argument);
		return false;
	}
	*slot_milliseconds = (uint16_t)delay;

	return true;
}

/* Parse "ID#DATA" or "ID#Rlength" into a schedule entry */
static bool parse_frame(const char *text, lin_usb_schedule_entry_t *entry)
{
	char *end = NULL;
	unsigned long identifier = strtoul(text, &end, 16);
	const char *position;

	memset(entry, 0, sizeof(*entry));

	if (end == text || *end != '#' || identifier > LIN_IDENTIFIER_MASK) {
		report_error("bad frame '%s': identifier must be 00..3F\n", text);
		return false;
	}
	entry->lin_id = (uint8_t)identifier;
	position = end + 1;

	if (*position == 'R' || *position == 'r') {
		unsigned long length = strtoul(position + 1, &end, 10);

		if (end == position + 1 || *end != '\0' || length < 1U || length > 8U) {
			report_error("bad frame '%s': use ID#R1 .. ID#R8\n", text);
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
			report_error("bad frame '%s': data is 1..8 hex bytes\n", text);
			return false;
		}
		entry->data[entry->dlc++] = (uint8_t)((high << 4) | low);
		position += 2;
	}

	if (entry->dlc == 0U) {
		report_error("bad frame '%s': data is 1..8 hex bytes\n", text);
		return false;
	}
	entry->direction = 0U; /* publish */

	return true;
}

/* -S TABLE: one slot per schedule entry, master frames published, the rest requested */
static bool frames_from_schedule_table(struct program_options *options)
{
	const struct ldf_schedule_table *table =
		ldf_find_table(&ldf_description, options->schedule_table_name);

	if (table == NULL) {
		report_error("no schedule table '%s' in %s\n",
			options->schedule_table_name, options->ldf_path);
		ldf_print_summary(&ldf_description, options->ldf_path);
		return false;
	}
	if (table->entry_count == 0U || table->entry_count > MAXIMUM_FRAMES) {
		report_error("table %s has %u entries, the adapter takes 1..%u\n",
			table->name, table->entry_count, MAXIMUM_FRAMES);
		return false;
	}

	for (unsigned int index = 0; index < table->entry_count; index++) {
		const struct ldf_frame *frame =
			&ldf_description.frames[table->entries[index].frame_index];
		lin_usb_schedule_entry_t *entry = &options->frames[index];

		memset(entry, 0, sizeof(*entry));
		entry->lin_id = frame->identifier;
		entry->dlc = frame->length;
		if (ldf_is_master(&ldf_description, frame->publisher)) {
			entry->direction = 0U; /* the adapter (master) publishes */
			memcpy(entry->data, frame->initial_data, frame->length);
		} else {
			entry->direction = 1U; /* a slave publishes: request */
		}
		options->slot_milliseconds[index] = table->entries[index].delay_milliseconds;
	}
	options->frame_count = table->entry_count;
	options->repeat_mode = true;

	return true;
}

/* -N NODE: the frames published by this slave become the answers */
static bool frames_from_node(struct program_options *options)
{
	if (ldf_is_master(&ldf_description, options->node_name)) {
		report_error("%s is the master, use -S TABLE\n", options->node_name);
		return false;
	}
	if (!ldf_is_slave(&ldf_description, options->node_name)) {
		report_error("no slave node '%s' in %s\n", options->node_name,
			options->ldf_path);
		ldf_print_summary(&ldf_description, options->ldf_path);
		return false;
	}

	for (unsigned int index = 0; index < ldf_description.frame_count; index++) {
		const struct ldf_frame *frame = &ldf_description.frames[index];
		lin_usb_schedule_entry_t *entry;

		if (strcmp(frame->publisher, options->node_name) != 0) {
			continue;
		}
		if (options->frame_count >= MAXIMUM_FRAMES) {
			report_error("node %s publishes more than %u frames\n",
				options->node_name, MAXIMUM_FRAMES);
			return false;
		}

		entry = &options->frames[options->frame_count++];
		memset(entry, 0, sizeof(*entry));
		entry->lin_id = frame->identifier;
		entry->dlc = frame->length;
		entry->direction = 0U; /* publish: answer the header */
		memcpy(entry->data, frame->initial_data, frame->length);
	}

	if (options->frame_count == 0U) {
		report_error("node %s publishes no frames\n", options->node_name);
		return false;
	}
	options->responder_mode = true;

	return true;
}

static bool frames_from_ldf(struct program_options *options)
{
	char error_text[160];

	if (ldf_load(options->ldf_path, &ldf_description, error_text, sizeof(error_text)) != 0) {
		report_error("%s: %s\n", options->ldf_path, error_text);
		return false;
	}
	ldf_loaded = true;

	if (!options->bitrate_given && ldf_description.bitrate >= 1000U &&
	    ldf_description.bitrate <= 20000U) {
		options->bitrate = ldf_description.bitrate;
	}
	if (!options->lin_version_given) {
		options->lin_version = ldf_is_lin_1(&ldf_description) ? LIN_USB_VERSION_1_3
								      : LIN_USB_VERSION_2_2A;
	}

	if ((options->schedule_table_name != NULL) == (options->node_name != NULL) ||
	    options->responder_mode) {
		report_error("with -f give either -S TABLE or -N NODE "
			     "(lininfo %s shows the file)\n",
			     options->ldf_path);
		ldf_print_summary(&ldf_description, options->ldf_path);
		return false;
	}

	return options->schedule_table_name != NULL ? frames_from_schedule_table(options)
						    : frames_from_node(options);
}

static bool parse_options(int argument_count, char **arguments, struct program_options *options)
{
	int option;

	memset(options, 0, sizeof(*options));
	options->bitrate = 19200U;
	options->lin_version = LIN_USB_VERSION_2_2A;

	while ((option = getopt(argument_count, arguments, "la:c:b:L:p:n:sxf:S:N:h")) != -1) {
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
				report_error("bitrate must be 1000..20000 bit/s\n");
				return false;
			}
			options->bitrate_given = true;
			break;
		case 'L':
			if (strcmp(optarg, "1") == 0 || strcmp(optarg, "1.3") == 0) {
				options->lin_version = LIN_USB_VERSION_1_3;
			} else if (strcmp(optarg, "2") == 0 || strncmp(optarg, "2.", 2) == 0) {
				options->lin_version = LIN_USB_VERSION_2_2A;
			} else {
				report_error("LIN version must be 1 or 2\n");
				return false;
			}
			options->lin_version_given = true;
			break;
		case 'p':
			options->period_milliseconds = (unsigned int)strtoul(optarg, NULL, 0);
			if (options->period_milliseconds < MINIMUM_SLOT_MILLISECONDS ||
			    options->period_milliseconds > MAXIMUM_SLOT_MILLISECONDS) {
				report_error("period must be 5..65535 ms\n");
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
		case 'f':
			options->ldf_path = optarg;
			break;
		case 'S':
			options->schedule_table_name = optarg;
			break;
		case 'N':
			options->node_name = optarg;
			break;
		default:
			return false;
		}
	}

	if (options->list_adapters) {
		return true;
	}

	if (options->ldf_path != NULL) {
		if (optind < argument_count) {
			report_error("with -f the frames come from the LDF, "
					"no ID#DATA arguments\n");
			return false;
		}
		return frames_from_ldf(options);
	}
	if (options->schedule_table_name != NULL || options->node_name != NULL) {
		report_error("-S and -N need an LDF file (-f)\n");
		return false;
	}

	if (optind >= argument_count) {
		return false;
	}

	for (int index = optind; index < argument_count; index++) {
		char frame_text[64];

		if (options->frame_count >= MAXIMUM_FRAMES) {
			report_error("at most %u frames\n", MAXIMUM_FRAMES);
			return false;
		}
		if (!parse_slot_delay(arguments[index], frame_text, sizeof(frame_text),
				      &options->slot_milliseconds[options->frame_count]) ||
		    !parse_frame(frame_text, &options->frames[options->frame_count])) {
			return false;
		}
		if (options->slot_milliseconds[options->frame_count] != 0U) {
			options->repeat_mode = true;
		}
		if (options->responder_mode &&
		    options->frames[options->frame_count].direction != 0U) {
			report_error("-s needs ID#DATA frames (the answers)\n");
			return false;
		}
		options->frame_count++;
	}

	if (options->period_milliseconds != 0U) {
		options->repeat_mode = true;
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
		} else if (options->slot_milliseconds[index] != 0U) {
			period = options->slot_milliseconds[index];
		} else if (options->period_milliseconds != 0U) {
			period = (uint16_t)options->period_milliseconds;
		} else if (options->repeat_mode || index + 1U < options->frame_count) {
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
		if (error_reported) {
			fprintf(stderr, "(%s -h shows the help)\n", arguments[0]);
		} else {
			print_usage(arguments[0]);
		}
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
	} else if (!options.repeat_mode) {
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
		report_error("responder%s%s on lin%u, %u frame(s), Ctrl+C to stop\n",
			options.node_name != NULL ? " " : "",
			options.node_name != NULL ? options.node_name : "", options.channel,
			options.frame_count);
	} else if (options.schedule_table_name != NULL) {
		report_error("schedule table %s on lin%u, %u slot(s), %u bit/s\n",
			options.schedule_table_name, options.channel, options.frame_count,
			options.bitrate);
	}

	while (!stop_requested) {
		lin_usb_host_frame_t frame;
		int result = lin_channel_read_frame(&adapter, options.channel, &frame,
						    READ_TIMEOUT_MILLISECONDS);

		if (result < 0) {
			report_error("read failed: %s\n", libusb_strerror(result));
			goto cleanup;
		}

		if (result == 0) {
			/* One-shot: give up when the adapter reports nothing */
			quiet_milliseconds += READ_TIMEOUT_MILLISECONDS;
			if (!options.repeat_mode && !options.responder_mode &&
			    quiet_milliseconds >= DEFAULT_ANSWER_TIMEOUT_MILLISECONDS) {
				report_error("no report from the adapter (bus powered?)\n");
				goto cleanup;
			}
			continue;
		}

		if (!is_own_frame(&options, &frame)) {
			continue;
		}

		quiet_milliseconds = 0;
		lin_print_frame(&frame, options.show_protected_identifier);
		if (ldf_loaded) {
			const struct ldf_frame *description = ldf_find_frame_by_identifier(
				&ldf_description, frame.lin_id & LIN_IDENTIFIER_MASK);

			if (description != NULL) {
				printf("  %s", description->name);
			}
		}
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
