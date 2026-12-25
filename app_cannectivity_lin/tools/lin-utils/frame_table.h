/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 Oleksii Mamontov <mamontov1@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 *
 * Table mode (-T) of lindump and linsend: one line per LIN ID, redrawn in
 * place, changed bytes in green.
 */

#ifndef FRAME_TABLE_H
#define FRAME_TABLE_H

#include <stdbool.h>
#include <stdint.h>

#include "ldf_parser.h"
#include "lin_usb_host.h"

#define FRAME_TABLE_IDENTIFIER_COUNT 64U

/* What the table shows besides the frames */
struct frame_table_view {
	const char *title;           /* first word of the header line */
	uint8_t channel;
	uint32_t bitrate;
	bool show_direction;         /* RX / TX column */
	const struct ldf_file *ldf;  /* frame names and lengths, NULL without an LDF */
};

struct frame_table_row {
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

struct frame_table {
	struct frame_table_row rows[FRAME_TABLE_IDENTIFIER_COUNT];
	unsigned long total_frames;
	unsigned long total_errors;
	unsigned long wakeup_count;
	bool bus_sleeping;
	bool opened;
	uint64_t last_redraw_milliseconds;
};

/* Switch to the screen of the table and draw it empty */
void frame_table_open(struct frame_table *table, const struct frame_table_view *view);

/* Take over a frame, drawn with the next redraw */
void frame_table_update(struct frame_table *table, const lin_usb_host_frame_t *frame);

/* Draw the table when the last redraw is old enough */
void frame_table_redraw(struct frame_table *table, const struct frame_table_view *view);

/*
 * Back to the shell, the final table is printed there. Does nothing if the table
 * is not open. Call it before an error message, or the message is lost.
 */
void frame_table_close(struct frame_table *table, const struct frame_table_view *view);

/* A frame that answered correctly, but with another length than in the LDF */
bool frame_length_differs(const struct ldf_frame *description, uint8_t length, uint8_t flags);

#endif /* FRAME_TABLE_H */
