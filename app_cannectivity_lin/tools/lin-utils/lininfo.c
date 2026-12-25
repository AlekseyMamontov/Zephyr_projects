/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 Oleksii Mamontov <mamontov1@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 *
 * lininfo - show what a LIN description file (LDF) describes: nodes, frames
 * with their initial data, schedule tables. No adapter needed.
 *
 *   lininfo test.ldf
 *
 * The names it shows are used by linsend -f FILE -S TABLE / -N NODE and by
 * lindump -f FILE.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ldf_parser.h"
#include "lin_usb_host.h"

/* Everything linsend -f / lindump -f take from the file */
static int print_ldf_information(const char *path)
{
	static struct ldf_file ldf;
	char error_text[160];

	if (ldf_load(path, &ldf, error_text, sizeof(error_text)) != 0) {
		fprintf(stderr, "lininfo: %s: %s\n", path, error_text);
		return -1;
	}

	printf("file:         %s\n", path);
	printf("LIN version:  %s (%s checksum)\n",
	       ldf.protocol_version[0] != '\0' ? ldf.protocol_version : "?",
	       ldf_is_lin_1(&ldf) ? "classic" : "enhanced");
	printf("bitrate:      %u bit/s\n", ldf.bitrate);
	printf("master:       %s\n", ldf.master);
	printf("slaves:      ");
	for (unsigned int index = 0; index < ldf.slave_count; index++) {
		printf(" %s", ldf.slaves[index]);
	}
	printf("\n\nframes:\n");
	printf("  ID  PID  NAME            PUBLISHER       LEN  INITIAL DATA\n");
	for (unsigned int index = 0; index < ldf.frame_count; index++) {
		const struct ldf_frame *frame = &ldf.frames[index];

		printf("  %02X   %02X  %-14.14s  %-14.14s  [%u] ", frame->identifier,
		       lin_protected_identifier(frame->identifier), frame->name, frame->publisher,
		       frame->length);
		if (frame->identifier == LIN_MASTER_REQUEST) {
			printf(" (diagnostic request, no data in the LDF)");
		} else if (ldf_is_master(&ldf, frame->publisher)) {
			for (uint8_t byte = 0; byte < frame->length; byte++) {
				printf(" %02X", frame->initial_data[byte]);
			}
		} else {
			printf(" (answered by the slave)");
		}
		printf("\n");
	}

	printf("\nschedule tables (linsend -f FILE -S TABLE):\n");
	for (unsigned int table_index = 0; table_index < ldf.table_count; table_index++) {
		const struct ldf_schedule_table *table = &ldf.tables[table_index];
		unsigned int cycle_milliseconds = 0;

		for (unsigned int index = 0; index < table->entry_count; index++) {
			cycle_milliseconds += table->entries[index].delay_milliseconds;
		}
		printf("  %s: %u slot(s), cycle %u ms%s\n", table->name, table->entry_count,
		       cycle_milliseconds,
		       table->entry_count > LIN_USB_MAX_SCHEDULE_ENTRIES
			       ? "  (check the slots of the adapter: linctl info)"
			       : "");

		for (unsigned int index = 0; index < table->entry_count; index++) {
			const struct ldf_frame *frame = &ldf.frames[table->entries[index].frame_index];

			if (table->entries[index].type != LDF_ENTRY_FRAME) {
				printf("    %5u ms  --  %-14.14s  %s\n",
				       table->entries[index].delay_milliseconds,
				       table->entries[index].name,
				       table->entries[index].type == LDF_ENTRY_SPORADIC
					       ? "sporadic, silent (no signal is updated)"
				       : table->entries[index].type == LDF_ENTRY_EVENT_TRIGGERED
					       ? "event triggered, linsend cannot run it"
					       : "node configuration, linsend cannot run it");
				continue;
			}

			printf("    %5u ms  %02X  %-14.14s  %s\n",
			       table->entries[index].delay_milliseconds, frame->identifier, frame->name,
			       frame->identifier == LIN_MASTER_REQUEST ? "silent, no request to send"
			       : ldf_is_master(&ldf, frame->publisher) ? "master sends the data"
								       : "request, slave answers");
		}
	}

	printf("\nslave nodes (linsend -f FILE -N NODE):\n");
	for (unsigned int slave = 0; slave < ldf.slave_count; slave++) {
		printf("  %-14s", ldf.slaves[slave]);
		for (unsigned int index = 0; index < ldf.frame_count; index++) {
			if (strcmp(ldf.frames[index].publisher, ldf.slaves[slave]) == 0) {
				printf(" %02X %s", ldf.frames[index].identifier, ldf.frames[index].name);
			}
		}
		printf("\n");
	}

	return 0;
}

int main(int argument_count, char **arguments)
{
	if (argument_count != 2 || strcmp(arguments[1], "-h") == 0) {
		fprintf(stderr,
			"Usage: %s FILE.ldf\n"
			"\n"
			"Show the nodes, frames and schedule tables of a LIN description file.\n"
			"Use them with: linsend -f FILE -S TABLE, linsend -f FILE -N NODE,\n"
			"lindump -f FILE.\n",
			arguments[0]);
		return EXIT_FAILURE;
	}

	return print_ldf_information(arguments[1]) == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
