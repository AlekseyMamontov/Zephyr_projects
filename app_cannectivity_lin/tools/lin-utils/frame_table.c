/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 Oleksii Mamontov <mamontov1@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include <endian.h>
#include <limits.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include "frame_table.h"

#define TABLE_REDRAW_INTERVAL_MILLISECONDS 100U
#define TABLE_HIGHLIGHT_MILLISECONDS       1000U

/* The table has a screen of its own: the scrollback of the shell is not touched */
#define TERMINAL_TABLE_SCREEN  "\033[?1049h"
#define TERMINAL_SHELL_SCREEN  "\033[?1049l"
/* A line wider than the window is cut: a wrapped line makes the table scroll */
#define TERMINAL_WRAP_OFF      "\033[?7l"
#define TERMINAL_WRAP_ON       "\033[?7h"
#define TERMINAL_CLEAR_SCREEN  "\033[2J"
#define TERMINAL_CURSOR_HOME   "\033[H"
#define TERMINAL_CLEAR_TO_END  "\033[J"
/* Clear up to the end of the line. The last column holds a stray character of a cut line */
#define TERMINAL_CLEAR_LINE    "\033[K\033[999G\033[K"
#define TERMINAL_HIDE_CURSOR   "\033[?25l"
#define TERMINAL_SHOW_CURSOR   "\033[?25h"
#define TERMINAL_GREEN         "\033[1;32m"
#define TERMINAL_RED           "\033[1;31m"
#define TERMINAL_YELLOW        "\033[1;33m"
#define TERMINAL_RESET         "\033[0m"

static uint64_t host_milliseconds(void)
{
	struct timespec now;

	clock_gettime(CLOCK_MONOTONIC, &now);

	return (uint64_t)now.tv_sec * 1000U + (uint64_t)now.tv_nsec / 1000000U;
}

bool frame_length_differs(const struct ldf_frame *description, uint8_t length, uint8_t flags)
{
	return description != NULL && (flags & LIN_USB_FRAME_FLAG_ERROR) == 0U &&
	       (flags & LIN_USB_FRAME_FLAG_WAKEUP) == 0U && length != description->length;
}

void frame_table_update(struct frame_table *table, const lin_usb_host_frame_t *frame)
{
	uint8_t identifier = frame->lin_id & LIN_IDENTIFIER_MASK;
	struct frame_table_row *row = &table->rows[identifier];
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

/* Lines of the table around the rows: header, blank, titles, blank, last line */
#define TABLE_FIXED_LINE_COUNT 5U

/* Rows that fit into the window */
static unsigned int visible_row_limit(void)
{
	struct winsize window;

	if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &window) != 0 || window.ws_row == 0U) {
		return UINT_MAX;
	}

	return window.ws_row > TABLE_FIXED_LINE_COUNT ? window.ws_row - TABLE_FIXED_LINE_COUNT
						      : 1U;
}

static void draw_table(struct frame_table *table, const struct frame_table_view *view,
		       unsigned int row_limit)
{
	uint64_t now = host_milliseconds();
	unsigned int drawn_rows = 0U;
	unsigned int hidden_rows = 0U;

	printf("%s  lin%u  %u bit/s  frames %lu  errors %lu  wakeups %lu  bus %s" TERMINAL_CLEAR_LINE
	       "\n",
	       view->title, view->channel, view->bitrate, table->total_frames, table->total_errors,
	       table->wakeup_count, table->bus_sleeping ? "SLEEP" : "awake");
	printf(TERMINAL_CLEAR_LINE "\n");
	printf("  ID  PID  %s%sLEN  DATA                      CHECKSUM  PERIOD     COUNT  ERRORS  STATE"
	       TERMINAL_CLEAR_LINE "\n", view->ldf != NULL ? "NAME            " : "",
	       view->show_direction ? "DIR  " : "");

	for (uint8_t identifier = 0; identifier < FRAME_TABLE_IDENTIFIER_COUNT; identifier++) {
		const struct frame_table_row *row = &table->rows[identifier];
		bool error = (row->last_flags & LIN_USB_FRAME_FLAG_ERROR) != 0U;
		bool responded = (row->last_flags & LIN_USB_FRAME_FLAG_RESPONDED) != 0U;
		const struct ldf_frame *description =
			view->ldf != NULL ? ldf_find_frame_by_identifier(view->ldf, identifier)
					  : NULL;

		/* With an LDF its frames are listed before they are seen */
		if (!row->seen && description == NULL) {
			continue;
		}
		if (drawn_rows >= row_limit) {
			hidden_rows++;
			continue;
		}
		drawn_rows++;

		printf("  %02X   %02X  ", identifier, lin_protected_identifier(identifier));
		if (view->ldf != NULL) {
			printf("%-14.14s  ", description != NULL ? description->name : "?");
		}
		if (view->show_direction) {
			printf("%s   ", !row->seen ? "- "
					: (row->last_flags & LIN_USB_FRAME_FLAG_SUBSCRIBER) != 0U
						? "RX"
						: "TX");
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
			printf(TERMINAL_RED "%s" TERMINAL_RESET,
			       row->length == 0U ? "framing" : "checksum or length");
		} else if (row->last_flags & LIN_USB_FRAME_FLAG_SLEEP) {
			printf(TERMINAL_YELLOW "SLEEP" TERMINAL_RESET);
		} else if (frame_length_differs(description, row->length, row->last_flags)) {
			printf(TERMINAL_YELLOW "length, LDF %u" TERMINAL_RESET, description->length);
		} else {
			printf("ok");
		}
		printf(TERMINAL_CLEAR_LINE "\n");
	}

	if (table->opened) {
		printf(TERMINAL_CLEAR_LINE "\nCtrl+C to exit");
		if (hidden_rows != 0U) {
			printf(", %u more frame(s): enlarge the window", hidden_rows);
		}
		printf(TERMINAL_CLEAR_TO_END);
	}
	fflush(stdout);
	table->last_redraw_milliseconds = now;
}

void frame_table_open(struct frame_table *table, const struct frame_table_view *view)
{
	printf(TERMINAL_TABLE_SCREEN TERMINAL_WRAP_OFF TERMINAL_HIDE_CURSOR TERMINAL_CLEAR_SCREEN
		       TERMINAL_CURSOR_HOME);
	table->opened = true;
	draw_table(table, view, visible_row_limit());
}

void frame_table_redraw(struct frame_table *table, const struct frame_table_view *view)
{
	if (host_milliseconds() - table->last_redraw_milliseconds >=
	    TABLE_REDRAW_INTERVAL_MILLISECONDS) {
		printf(TERMINAL_CURSOR_HOME);
		draw_table(table, view, visible_row_limit());
	}
}

void frame_table_close(struct frame_table *table, const struct frame_table_view *view)
{
	if (!table->opened) {
		return;
	}

	/* Back to the shell, the final table stays there as normal text */
	table->opened = false;
	printf(TERMINAL_SHOW_CURSOR TERMINAL_WRAP_ON TERMINAL_SHELL_SCREEN);
	draw_table(table, view, UINT_MAX);
}
