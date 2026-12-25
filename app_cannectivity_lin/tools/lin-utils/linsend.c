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
 *   30#R             request, response of unknown length (1..8 bytes)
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
 * requests), -N NODE answers the frames of a slave node and reads the
 * frames it subscribes to. With -I the node is strict, as a LIN 2.x slave
 * task: headers of other frames are ignored, not read and not shown.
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

#include "frame_table.h"
#include "ldf_parser.h"
#include "lin_usb_host.h"

/*
 * Frames linsend can collect: the whole LIN identifier space. The adapter
 * reports how many slots one of its tables has (16 by default).
 */
#define MAXIMUM_FRAMES                 64U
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
	bool table_mode;                  /* -T */
	lin_usb_schedule_entry_t frames[MAXIMUM_FRAMES];
	uint16_t slot_milliseconds[MAXIMUM_FRAMES]; /* @DELAY of the frame, 0 = not given */
	unsigned int frame_count;
	bool bitrate_given;               /* -b given: overrides LIN_speed of the LDF */
	bool lin_version_given;           /* -L given: overrides the LDF protocol version */
	const char *ldf_path;             /* -f */
	const char *schedule_table_name;  /* -S */
	const char *node_name;            /* -N */
	bool strict_node;                 /* -I: ignore frames the node neither sends nor reads */
	bool needs_frame_directions;      /* -I or ID#R: needs the extended firmware */
	unsigned int published_count;     /* -N: frames 0..published_count-1 are answers */
	unsigned int silent_count;        /* -S: MasterReq and sporadic slots, nothing is sent */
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
		"Send LIN frames (up to %u, or the slots of the adapter's table).\n"
		"FRAME is ID#DATA or ID#Rlength, in hex:\n"
		"  11#0102AABB     publish header 0x11 with data 01 02 AA BB\n"
		"  11#01.02.AA.BB  the same\n"
		"  30#R8           send header 0x30 and read 8 bytes of slave response\n"
		"  30#R            send header 0x30, response of unknown length (1..8)\n"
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
		"              and read the frames it subscribes to\n"
		"  -I          strict node (with -N or -s): ignore the headers of other\n"
		"              frames, like a LIN 2.x slave task (default: show them all)\n"
		"  -T          table mode: one line per LIN ID, changed bytes in green\n"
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
		"  %s -f test.ldf -N Slave1 -I  the same, as a strict LIN node\n"
		"\n"
		"The adapter serves one program at a time: run linsend on an adapter\n"
		"that is not used by CANgaroo or lindump.\n",
		program_name, MAXIMUM_FRAMES, program_name, program_name, program_name,
		program_name, program_name, program_name, program_name, program_name);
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

/* Parse "ID#DATA", "ID#Rlength" or "ID#R" into a schedule entry */
static bool parse_frame(const char *text, lin_usb_schedule_entry_t *entry,
			bool *needs_frame_directions)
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
		unsigned long length;

		if (position[1] == '\0') {
			/* Response of unknown length: 1..8 bytes, the adapter detects it */
			entry->direction = LIN_USB_DIRECTION_SUBSCRIBER_AUTO_LENGTH;
			entry->dlc = 0U;
			*needs_frame_directions = true;
			return true;
		}

		length = strtoul(position + 1, &end, 10);
		if (end == position + 1 || *end != '\0' || length < 1U || length > 8U) {
			report_error("bad frame '%s': use ID#R1 .. ID#R8 or ID#R\n", text);
			return false;
		}
		entry->direction = LIN_USB_DIRECTION_SUBSCRIBER; /* read the slave response */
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
	entry->direction = LIN_USB_DIRECTION_PUBLISHER;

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
		report_error("table %s has %u entries, linsend takes 1..%u\n",
			table->name, table->entry_count, MAXIMUM_FRAMES);
		return false;
	}

	for (unsigned int index = 0; index < table->entry_count; index++) {
		const struct ldf_frame *frame =
			&ldf_description.frames[table->entries[index].frame_index];
		lin_usb_schedule_entry_t *entry = &options->frames[index];

		memset(entry, 0, sizeof(*entry));
		options->slot_milliseconds[index] = table->entries[index].delay_milliseconds;

		if (table->entries[index].type == LDF_ENTRY_SPORADIC) {
			/* No signal is updated here: the slot is empty (LIN 2.2A 2.3.3.3) */
			entry->direction = LIN_USB_DIRECTION_DISABLED;
			options->needs_frame_directions = true;
			options->silent_count++;
			continue;
		}
		if (table->entries[index].type != LDF_ENTRY_FRAME) {
			report_error("table %s: %s is not supported (%s)\n", table->name,
				     table->entries[index].name,
				     table->entries[index].type == LDF_ENTRY_EVENT_TRIGGERED
					     ? "event triggered frame"
					     : "node configuration command");
			return false;
		}
		entry->lin_id = frame->identifier;
		entry->dlc = frame->length;
		if (frame->identifier == LIN_MASTER_REQUEST) {
			/*
			 * There is no diagnostic request to send: the slot stays silent
			 * (LIN 2.2A 2.3.3.4). Data 00 .. would be the go-to-sleep command.
			 */
			entry->direction = LIN_USB_DIRECTION_DISABLED;
			options->needs_frame_directions = true;
			options->silent_count++;
		} else if (ldf_is_master(&ldf_description, frame->publisher)) {
			/* the adapter (master) publishes */
			entry->direction = LIN_USB_DIRECTION_PUBLISHER;
			memcpy(entry->data, frame->initial_data, frame->length);
		} else {
			/* a slave publishes: request */
			entry->direction = LIN_USB_DIRECTION_SUBSCRIBER;
		}
	}
	options->frame_count = table->entry_count;
	options->repeat_mode = true;

	if (options->silent_count == options->frame_count) {
		report_error("table %s has only silent slots, there is nothing to send\n",
			table->name);
		return false;
	}
	if (options->silent_count != 0U) {
		fprintf(stderr, "linsend: %u slot(s) stay silent (MasterReq or sporadic, nothing to send)\n",
			options->silent_count);
	}

	return true;
}

/*
 * -N NODE: the frames published by this slave become the answers, the frames
 * it subscribes to are read with their LDF length
 */
static bool frames_from_node(struct program_options *options)
{
	unsigned int published_count = 0U;
	unsigned int subscribed_count = 0U;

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

	/*
	 * Pass 0: the frames the node publishes, pass 1: the frames it
	 * subscribes to. The answers come first, so if the adapter has fewer
	 * slots, only frames to read are dropped (like CANgaroo).
	 */
	for (unsigned int pass = 0; pass < 2U; pass++) {
		for (unsigned int index = 0; index < ldf_description.frame_count; index++) {
			const struct ldf_frame *frame = &ldf_description.frames[index];
			bool publishes = strcmp(frame->publisher, options->node_name) == 0;
			bool subscribes = !publishes &&
					  ldf_node_subscribes_frame(&ldf_description, frame,
								    options->node_name);
			lin_usb_schedule_entry_t *entry;

			if (pass == 0U ? !publishes : !subscribes) {
				continue;
			}
			if (options->frame_count >= MAXIMUM_FRAMES) {
				report_error("node %s sends and reads more than %u frames\n",
					options->node_name, MAXIMUM_FRAMES);
				return false;
			}

			entry = &options->frames[options->frame_count++];
			memset(entry, 0, sizeof(*entry));
			entry->lin_id = frame->identifier;
			entry->dlc = frame->length;
			if (publishes) {
				/* answer the header with the initial values of the signals */
				entry->direction = LIN_USB_DIRECTION_PUBLISHER;
				memcpy(entry->data, frame->initial_data, frame->length);
				published_count++;
			} else {
				/* read the response of another node */
				entry->direction = LIN_USB_DIRECTION_SUBSCRIBER;
				subscribed_count++;
			}
		}
	}

	if (options->frame_count == 0U) {
		report_error("node %s neither publishes nor subscribes to a frame\n",
			options->node_name);
		return false;
	}
	options->responder_mode = true;
	options->published_count = published_count;
	fprintf(stderr, "linsend: node %s answers %u frame(s), reads %u frame(s)\n",
		options->node_name, published_count, subscribed_count);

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

	while ((option = getopt(argument_count, arguments, "la:c:b:L:p:n:sxTf:S:N:Ih")) != -1) {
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
		case 'T':
			options->table_mode = true;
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
		case 'I':
			options->strict_node = true;
			options->needs_frame_directions = true;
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
		    !parse_frame(frame_text, &options->frames[options->frame_count],
				 &options->needs_frame_directions)) {
			return false;
		}
		if (options->slot_milliseconds[options->frame_count] != 0U) {
			options->repeat_mode = true;
		}
		if (options->responder_mode &&
		    options->frames[options->frame_count].direction !=
			    LIN_USB_DIRECTION_PUBLISHER) {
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

/* LIN 2.2A 2.4.2: a slot must be longer than TFrame_Maximum (1.4 * nominal length) */
static void check_slot_length(const struct program_options *options,
			      const lin_usb_schedule_entry_t *entry, unsigned int period)
{
	unsigned int data_length = entry->dlc != 0U ? entry->dlc : 8U;
	unsigned int bits = 34U + 10U * (data_length + 1U);
	unsigned int microseconds = (unsigned int)((bits * 1400000ULL) / options->bitrate);

	if (entry->direction != LIN_USB_DIRECTION_DISABLED && period * 1000U <= microseconds) {
		fprintf(stderr,
			"linsend: warning: slot %u ms of frame %02X is shorter than the longest "
			"frame (%u.%u ms)\n",
			period, entry->lin_id, microseconds / 1000U, microseconds % 1000U / 100U);
	}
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

		if (!options->responder_mode) {
			check_slot_length(options, &entry, period);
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

/*
 * The frames must fit into one table of the adapter. A schedule (-S, ID#DATA
 * arguments) cannot be cut: error. For -N only frames to read are dropped,
 * the answers of the node are kept.
 */
static bool fit_to_adapter(struct program_options *options, unsigned int schedule_entries)
{
	if (options->frame_count <= schedule_entries) {
		return true;
	}

	if (options->node_name == NULL || options->published_count > schedule_entries) {
		report_error("%u frames, the adapter takes %u per table\n", options->frame_count,
			schedule_entries);
		return false;
	}

	fprintf(stderr,
		"linsend: warning: the adapter takes %u frames per table, %u frame(s) to read "
		"are dropped:",
		schedule_entries, options->frame_count - schedule_entries);
	for (unsigned int index = schedule_entries; index < options->frame_count; index++) {
		fprintf(stderr, " %02X", options->frames[index].lin_id);
	}
	fprintf(stderr, "\n");
	options->frame_count = schedule_entries;

	return true;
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

static void print_frame(const lin_usb_host_frame_t *frame, const struct program_options *options)
{
	lin_print_frame(frame, options->show_protected_identifier);
	if (ldf_loaded && (frame->flags & LIN_USB_FRAME_FLAG_WAKEUP) == 0U) {
		const struct ldf_frame *description = ldf_find_frame_by_identifier(
			&ldf_description, frame->lin_id & LIN_IDENTIFIER_MASK);

		if (description != NULL) {
			printf("  %s", description->name);
		}
	}
	printf("\n");
}

int main(int argument_count, char **arguments)
{
	struct program_options options;
	struct lin_adapter adapter;
	static struct frame_table table;
	struct frame_table_view view;
	unsigned long frames_expected;
	unsigned long frames_reported = 0;
	unsigned long errors_reported = 0;
	unsigned int quiet_milliseconds = 0;
	uint32_t features = 0U;
	unsigned int schedule_entries = 0U;
	int exit_code = EXIT_FAILURE;

	if (!parse_options(argument_count, arguments, &options)) {
		if (error_reported) {
			fprintf(stderr, "(%s -h shows the help)\n", arguments[0]);
		} else {
			print_usage(arguments[0]);
		}
		return EXIT_FAILURE;
	}
	if (options.strict_node && !options.list_adapters && !options.responder_mode) {
		report_error("-I is for a responder: use it with -N NODE or -s\n");
		fprintf(stderr, "(%s -h shows the help)\n", arguments[0]);
		return EXIT_FAILURE;
	}

	view = (struct frame_table_view){
		.title = "linsend",
		.channel = options.channel,
		.bitrate = options.bitrate,
		.show_direction = true,
		.ldf = ldf_loaded ? &ldf_description : NULL,
	};

	if (lin_adapter_initialize(&adapter, "linsend") != 0) {
		return EXIT_FAILURE;
	}

	if (options.list_adapters) {
		(void)lin_adapter_list(&adapter);
		lin_adapter_close(&adapter);
		return EXIT_SUCCESS;
	}

	signal(SIGINT, handle_stop_signal);
	signal(SIGTERM, handle_stop_signal);
	if (!options.table_mode) {
		setvbuf(stdout, NULL, _IOLBF, 0);
	}

	if (lin_adapter_open(&adapter, options.adapter_index, "linsend") != 0) {
		goto cleanup;
	}

	if (lin_adapter_read_device_config(&adapter, options.channel, &features,
					   &schedule_entries) != 0) {
		report_error("cannot read the configuration of the adapter\n");
		goto cleanup;
	}
	if (options.needs_frame_directions &&
	    (features & LIN_USB_FEATURE_FRAME_DIRECTIONS) == 0U) {
		report_error("the adapter firmware does not support %s: update the firmware\n",
			     options.strict_node             ? "-I (strict node)"
			     : options.silent_count != 0U ? "silent slots"
							  : "ID#R (unknown length)");
		goto cleanup;
	}
	if (!fit_to_adapter(&options, schedule_entries)) {
		goto cleanup;
	}

	/* 0 = no limit (responder, or a period without -n) */
	if (options.responder_mode) {
		frames_expected = 0U;
	} else if (!options.repeat_mode) {
		frames_expected = options.frame_count;
	} else {
		frames_expected =
			options.cycle_count * (options.frame_count - options.silent_count);
	}

	if (lin_channel_configure(&adapter, options.channel, options.bitrate, options.lin_version,
				  !options.responder_mode ? LIN_CHANNEL_ROLE_COMMANDER
				  : options.strict_node   ? LIN_CHANNEL_ROLE_STRICT_RESPONDER
							  : LIN_CHANNEL_ROLE_RESPONDER,
				  "linsend") != 0 ||
	    upload_frames(&adapter, &options) != 0 ||
	    lin_channel_start(&adapter, options.channel, (uint8_t)options.frame_count,
			      "linsend") != 0) {
		goto cleanup;
	}

	if (options.responder_mode) {
		report_error("%sresponder%s%s on lin%u, %u frame(s), Ctrl+C to stop\n",
			options.strict_node ? "strict " : "",
			options.node_name != NULL ? " " : "",
			options.node_name != NULL ? options.node_name : "", options.channel,
			options.frame_count);
	} else if (options.schedule_table_name != NULL) {
		report_error("schedule table %s on lin%u, %u slot(s), %u bit/s\n",
			options.schedule_table_name, options.channel, options.frame_count,
			options.bitrate);
	}

	if (options.table_mode) {
		frame_table_open(&table, &view);
	}

	while (!stop_requested) {
		lin_usb_host_frame_t frame;
		int result = lin_channel_read_frame(&adapter, options.channel, &frame,
						    READ_TIMEOUT_MILLISECONDS);
		bool own_frame;

		if (options.table_mode) {
			frame_table_redraw(&table, &view);
		}
		if (result < 0) {
			frame_table_close(&table, &view);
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

		/*
		 * A responder shows everything the adapter reports: all frames of the
		 * bus, or with -I only the frames of the node. A master shows its slots.
		 */
		own_frame = is_own_frame(&options, &frame);
		if (!own_frame && !options.responder_mode) {
			continue;
		}

		quiet_milliseconds = 0;
		if (options.table_mode) {
			frame_table_update(&table, &frame);
		} else {
			print_frame(&frame, &options);
		}

		frames_reported++;
		if (own_frame && (frame.flags & LIN_USB_FRAME_FLAG_ERROR) != 0U) {
			errors_reported++;
		}
		if (frames_expected != 0U && frames_reported >= frames_expected) {
			break;
		}
	}

	exit_code = errors_reported == 0U ? EXIT_SUCCESS : EXIT_FAILURE;

cleanup:
	frame_table_close(&table, &view);
	if (adapter.interface_claimed) {
		lin_channel_stop(&adapter, options.channel);
	}
	lin_adapter_close(&adapter);

	return exit_code;
}
