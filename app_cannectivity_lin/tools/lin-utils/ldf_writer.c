/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 Oleksii Mamontov <mamontov1@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 *
 * Draft LDF from the frames seen on the bus.
 */

#include "ldf_writer.h"

#include <endian.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define LIN_IDENTIFIER_MASK           0x3FU
#define LIN_MASTER_REQUEST_IDENTIFIER 0x3CU
#define LIN_SLAVE_RESPONSE_IDENTIFIER 0x3DU

/*
 * Schedule delays are rounded to the usual slot grid: multiples of 10 ms,
 * 5 ms for faster tables.
 */
#define DELAY_ROUNDING_MILLISECONDS      10U
#define FAST_DELAY_ROUNDING_MILLISECONDS 5U
/* Delay used when no repeating schedule was found */
#define FALLBACK_DELAY_MILLISECONDS 10U

/* Answered frames are published by the master, unanswered ones by this node */
#define UNKNOWN_NODE_NAME "Unknown"
#define SLAVE_NODE_NAME   "Slave1"

void ldf_capture_add(struct ldf_capture *capture, const lin_usb_host_frame_t *frame)
{
	uint8_t identifier = frame->lin_id & LIN_IDENTIFIER_MASK;
	struct ldf_capture_frame *entry = &capture->frames[identifier];
	bool error = (frame->flags & LIN_USB_FRAME_FLAG_ERROR) != 0U;
	size_t position;

	if ((frame->flags & (LIN_USB_FRAME_FLAG_WAKEUP | LIN_USB_FRAME_FLAG_SLEEP)) != 0U) {
		return; /* bus management, not part of the schedule */
	}

	if (!entry->seen) {
		entry->seen = true;
		entry->first_seen_order = capture->identifiers_seen++;
	}
	entry->frame_count++;
	capture->total_frames++;

	if (!error && frame->dlc >= 1U && frame->dlc <= 8U) {
		entry->answered = true;
		entry->length = frame->dlc;
		memcpy(entry->data, frame->data, frame->dlc);
		if (frame->flags & LIN_USB_FRAME_FLAG_ENHANCED_CS) {
			entry->enhanced_count++;
		} else {
			entry->classic_count++;
		}
	}

	position = capture->sequence_count % LDF_CAPTURE_SEQUENCE_LENGTH;
	capture->sequence_identifiers[position] = identifier;
	capture->sequence_milliseconds[position] = le32toh(frame->timestamp_ms);
	capture->sequence_count++;
}

/* Frame number "back" counted from the newest one (back 0 = newest) */
static uint8_t sequence_identifier(const struct ldf_capture *capture, size_t back)
{
	return capture->sequence_identifiers[(capture->sequence_count - 1U - back) %
					     LDF_CAPTURE_SEQUENCE_LENGTH];
}

static uint32_t sequence_time(const struct ldf_capture *capture, size_t back)
{
	return capture->sequence_milliseconds[(capture->sequence_count - 1U - back) %
					      LDF_CAPTURE_SEQUENCE_LENGTH];
}

static size_t sequence_available(const struct ldf_capture *capture)
{
	return capture->sequence_count < LDF_CAPTURE_SEQUENCE_LENGTH ? capture->sequence_count
								      : LDF_CAPTURE_SEQUENCE_LENGTH;
}

/*
 * Shortest cycle length L for which the newest frames repeat every L frames.
 * At least two whole cycles must have been seen. Returns 0 when none is found.
 */
static unsigned int find_schedule_cycle(const struct ldf_capture *capture)
{
	size_t available = sequence_available(capture);

	for (unsigned int cycle = 1; cycle <= LDF_CAPTURE_MAXIMUM_CYCLE; cycle++) {
		size_t compared = available - cycle;
		bool repeats = true;

		if (available < 2U * cycle) {
			break;
		}
		/* Compare up to three cycles back, a long capture may have changed tables */
		if (compared > 3U * cycle) {
			compared = 3U * cycle;
		}
		for (size_t back = 0; back < compared && repeats; back++) {
			repeats = sequence_identifier(capture, back) ==
				  sequence_identifier(capture, back + cycle);
		}
		if (repeats) {
			return cycle;
		}
	}

	return 0;
}

static void frame_name(uint8_t identifier, char *name, size_t name_size)
{
	if (identifier == LIN_MASTER_REQUEST_IDENTIFIER) {
		snprintf(name, name_size, "MasterReq");
	} else if (identifier == LIN_SLAVE_RESPONSE_IDENTIFIER) {
		snprintf(name, name_size, "SlaveResp");
	} else {
		snprintf(name, name_size, "Frame_%02X", identifier);
	}
}

static bool is_diagnostic(uint8_t identifier)
{
	return identifier == LIN_MASTER_REQUEST_IDENTIFIER ||
	       identifier == LIN_SLAVE_RESPONSE_IDENTIFIER;
}

/* Identifiers seen on the bus in ascending order, diagnostics left out */
static unsigned int ordered_identifiers(const struct ldf_capture *capture, uint8_t *identifiers)
{
	unsigned int count = 0;

	for (uint8_t identifier = 0; identifier < LDF_CAPTURE_IDENTIFIER_COUNT; identifier++) {
		if (capture->frames[identifier].seen && !is_diagnostic(identifier)) {
			identifiers[count++] = identifier;
		}
	}

	return count;
}

static unsigned int round_delay(double milliseconds, unsigned int step)
{
	unsigned int rounded = (unsigned int)(milliseconds / step + 0.5) * step;

	return rounded < step ? step : rounded;
}

struct captured_schedule {
	uint8_t identifiers[LDF_CAPTURE_MAXIMUM_CYCLE];
	unsigned int delays[LDF_CAPTURE_MAXIMUM_CYCLE];
	unsigned int entry_count;
	unsigned int cycle_milliseconds; /* measured, 0 when no cycle was found */
	unsigned int rounding_milliseconds;
};

/*
 * The schedule: the last cycle of the bus. The delay of an entry is the time
 * from its header to the next header, averaged over the cycles seen and
 * rounded; the rounded delays are corrected so that they add up to the
 * measured cycle.
 */
static void build_schedule(const struct ldf_capture *capture, struct captured_schedule *schedule)
{
	unsigned int cycle = find_schedule_cycle(capture);
	size_t available = sequence_available(capture);
	size_t cycles_measured;
	unsigned int first_position = 0;
	unsigned int lowest_identifier = ~0U;
	unsigned int rounded_sum = 0;
	unsigned int largest_position = 0;
	double cycle_sum = 0.0;

	memset(schedule, 0, sizeof(*schedule));
	schedule->rounding_milliseconds = DELAY_ROUNDING_MILLISECONDS;

	if (cycle == 0U) {
		uint8_t identifiers[LDF_CAPTURE_IDENTIFIER_COUNT];

		schedule->entry_count = ordered_identifiers(capture, identifiers);
		if (schedule->entry_count > LDF_CAPTURE_MAXIMUM_CYCLE) {
			schedule->entry_count = LDF_CAPTURE_MAXIMUM_CYCLE;
		}
		for (unsigned int index = 0; index < schedule->entry_count; index++) {
			schedule->identifiers[index] = identifiers[index];
			schedule->delays[index] = FALLBACK_DELAY_MILLISECONDS;
		}
		return;
	}

	/* Whole cycles available for the averages (the first frame has no previous one) */
	cycles_measured = (available - 1U) / cycle;
	if (cycles_measured > 3U) {
		cycles_measured = 3U;
	}

	/*
	 * Where the real table starts cannot be seen on the bus: start it with
	 * the lowest identifier
	 */
	for (unsigned int position = 0; position < cycle; position++) {
		uint8_t identifier = sequence_identifier(capture, cycle - 1U - position);

		if (identifier < lowest_identifier) {
			lowest_identifier = identifier;
			first_position = position;
		}
	}

	/* Average slot below 10 ms: round to 5 ms */
	for (size_t measured = 0; measured < cycles_measured; measured++) {
		cycle_sum += (double)(uint32_t)(sequence_time(capture, measured * cycle) -
						sequence_time(capture, (measured + 1U) * cycle));
	}
	if (cycle_sum / (double)cycles_measured / (double)cycle < DELAY_ROUNDING_MILLISECONDS) {
		schedule->rounding_milliseconds = FAST_DELAY_ROUNDING_MILLISECONDS;
	}
	cycle_sum = 0.0;

	for (unsigned int index = 0; index < cycle; index++) {
		unsigned int position = (first_position + index) % cycle;
		/* frames back from the newest of this position in the last cycle */
		size_t back = cycle - 1U - position;
		double delay_sum = 0.0;

		for (size_t measured = 0; measured < cycles_measured; measured++) {
			size_t this_back = back + measured * cycle;

			if (back == 0U) {
				/* Newest frame has no next one yet: use the cycles before */
				this_back += cycle;
			}
			/* The slot lasts from its header to the next header */
			delay_sum += (double)(uint32_t)(sequence_time(capture, this_back - 1U) -
							sequence_time(capture, this_back));
		}

		schedule->identifiers[index] = sequence_identifier(capture, back);
		schedule->delays[index] =
			round_delay(delay_sum / (double)cycles_measured, schedule->rounding_milliseconds);
		cycle_sum += delay_sum;
		rounded_sum += schedule->delays[index];
		if (schedule->delays[index] > schedule->delays[largest_position]) {
			largest_position = index;
		}
	}

	schedule->entry_count = cycle;
	schedule->cycle_milliseconds = (unsigned int)(cycle_sum / (double)cycles_measured + 0.5);

	/* Keep the cycle: put the rounding difference on the longest slot */
	if (schedule->cycle_milliseconds > rounded_sum) {
		schedule->delays[largest_position] += schedule->cycle_milliseconds - rounded_sum;
	} else if (rounded_sum - schedule->cycle_milliseconds <
		   schedule->delays[largest_position] - schedule->rounding_milliseconds) {
		schedule->delays[largest_position] -= rounded_sum - schedule->cycle_milliseconds;
	}
}

static void print_speed(FILE *file, uint32_t bitrate)
{
	fprintf(file, "LIN_speed = %g kbps;\n", (double)bitrate / 1000.0);
}

int ldf_capture_write(const struct ldf_capture *capture, const char *path, uint32_t bitrate,
		      char *summary_text, size_t summary_text_size, char *error_text,
		      size_t error_text_size)
{
	static struct captured_schedule schedule;
	uint8_t identifiers[LDF_CAPTURE_IDENTIFIER_COUNT];
	unsigned int identifier_count = ordered_identifiers(capture, identifiers);
	unsigned long enhanced_total = 0;
	unsigned long classic_total = 0;
	bool unknown_used = false;
	char time_text[32];
	time_t now = time(NULL);
	FILE *file;

	if (identifier_count == 0U) {
		snprintf(error_text, error_text_size, "no frames were seen, nothing to write");
		return -1;
	}

	for (unsigned int index = 0; index < identifier_count; index++) {
		const struct ldf_capture_frame *entry = &capture->frames[identifiers[index]];

		enhanced_total += entry->enhanced_count;
		classic_total += entry->classic_count;
		if (!entry->answered) {
			unknown_used = true;
		}
	}
	build_schedule(capture, &schedule);

	file = fopen(path, "w");
	if (file == NULL) {
		snprintf(error_text, error_text_size, "cannot create the file");
		return -1;
	}

	strftime(time_text, sizeof(time_text), "%Y-%m-%d %H:%M", localtime(&now));
	fprintf(file,
		"/* Draft captured by lindump from the LIN bus, %s.\n"
		" * Bus: %u bit/s, %lu frames, %u identifiers.\n"
		" *\n"
		" * CHECK BEFORE USE:\n"
		" * - Every answered frame is published by \"Master\": the monitor cannot\n"
		" *   see which node sent a response. Move the frames of a slave to that\n"
		" *   slave (Frames: publisher, Signals: publisher and subscriber).\n"
		" * - Frames that never got an answer are published by \"" UNKNOWN_NODE_NAME "\";\n"
		" *   their length 8 is a guess.\n"
		" * - One signal per byte; the initial values are the last data seen.\n"
		" * - Schedule: the order and the delays are measured from the header\n"
		" *   times; the delays are rounded to %u ms; the whole cycle%s.\n"
		" */\n\n",
		time_text, bitrate, capture->total_frames, identifier_count,
		schedule.cycle_milliseconds != 0U ? schedule.rounding_milliseconds
						  : FALLBACK_DELAY_MILLISECONDS,
		schedule.cycle_milliseconds != 0U ? " is measured"
						  : ": no repeating schedule found, 10 ms slots");
	if (schedule.cycle_milliseconds != 0U) {
		fprintf(file, "/* Measured cycle: %u ms, %u slots. */\n\n", schedule.cycle_milliseconds,
			schedule.entry_count);
	}

	fprintf(file, "LIN_description_file;\n");
	fprintf(file, "LIN_protocol_version = \"%s\";\n", classic_total > enhanced_total ? "1.3" : "2.1");
	fprintf(file, "LIN_language_version = \"%s\";\n", classic_total > enhanced_total ? "1.3" : "2.1");
	print_speed(file, bitrate);
	if (classic_total != 0U && enhanced_total != 0U) {
		fprintf(file, "/* Mixed checksums seen: %lu enhanced, %lu classic */\n", enhanced_total,
			classic_total);
	}

	fprintf(file, "\nNodes {\n  Master: Master, 5 ms, 0.1 ms;\n  Slaves: " SLAVE_NODE_NAME "%s;\n}\n",
		unknown_used ? ", " UNKNOWN_NODE_NAME : "");

	/* Signals: one byte each */
	fprintf(file, "\nSignals {\n");
	for (unsigned int index = 0; index < identifier_count; index++) {
		uint8_t identifier = identifiers[index];
		const struct ldf_capture_frame *entry = &capture->frames[identifier];
		uint8_t length = entry->answered ? entry->length : 8U;

		for (uint8_t byte = 0; byte < length; byte++) {
			fprintf(file, "  Frame_%02X_%u: 8, 0x%02X, %s, %s;\n", identifier, byte,
				entry->answered ? entry->data[byte] : 0U,
				entry->answered ? "Master" : UNKNOWN_NODE_NAME,
				entry->answered ? SLAVE_NODE_NAME : "Master");
		}
	}
	fprintf(file, "}\n");

	/* Frames */
	fprintf(file, "\nFrames {\n");
	for (unsigned int index = 0; index < identifier_count; index++) {
		uint8_t identifier = identifiers[index];
		const struct ldf_capture_frame *entry = &capture->frames[identifier];
		uint8_t length = entry->answered ? entry->length : 8U;

		fprintf(file, "  Frame_%02X: 0x%02X, %s, %u {", identifier, identifier,
			entry->answered ? "Master" : UNKNOWN_NODE_NAME, length);
		if (!entry->answered) {
			fprintf(file, "  /* no answer seen */");
		}
		fprintf(file, "\n");
		for (uint8_t byte = 0; byte < length; byte++) {
			fprintf(file, "    Frame_%02X_%u, %u;\n", identifier, byte, byte * 8U);
		}
		fprintf(file, "  }\n");
	}
	fprintf(file, "}\n");

	/* Node attributes, as in the test files, so that other tools accept the file */
	fprintf(file, "\nNode_attributes {\n");
	for (unsigned int node = 0; node < (unknown_used ? 2U : 1U); node++) {
		const char *node_name = node == 0U ? SLAVE_NODE_NAME : UNKNOWN_NODE_NAME;

		fprintf(file,
			"  %s {\n"
			"    LIN_protocol = \"2.1\";\n"
			"    configured_NAD = 0x%02X;\n"
			"    initial_NAD = 0x%02X;\n"
			"    product_id = 0x0000, 0x0000, 0;\n"
			"    P2_min = 50 ms;\n"
			"    ST_min = 0 ms;\n"
			"    N_As_timeout = 1000 ms;\n"
			"    N_Cr_timeout = 1000 ms;\n"
			"  }\n",
			node_name, node + 1U, node + 1U);
	}
	fprintf(file, "}\n");

	/* Schedule table */
	fprintf(file, "\nSchedule_tables {\n  Captured {\n");
	for (unsigned int index = 0; index < schedule.entry_count; index++) {
		char name[16];

		frame_name(schedule.identifiers[index], name, sizeof(name));
		fprintf(file, "    %s delay %u ms;\n", name, schedule.delays[index]);
	}
	fprintf(file, "  }\n}\n");

	if (fclose(file) != 0) {
		snprintf(error_text, error_text_size, "cannot write the file");
		return -1;
	}

	if (schedule.cycle_milliseconds != 0U) {
		snprintf(summary_text, summary_text_size,
			 "%u frame(s), schedule Captured: %u slot(s), cycle %u ms", identifier_count,
			 schedule.entry_count, schedule.cycle_milliseconds);
	} else {
		snprintf(summary_text, summary_text_size,
			 "%u frame(s), no repeating schedule found (10 ms slots written)",
			 identifier_count);
	}

	return 0;
}
