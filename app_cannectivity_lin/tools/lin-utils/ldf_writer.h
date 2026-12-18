/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 Oleksii Mamontov <mamontov1@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 *
 * Draft LDF from the frames seen on the bus (lindump -w FILE).
 *
 * What the monitor sees: identifiers, lengths, data, checksum type and the
 * order and timing of the frames (the adapter stamps each frame with the
 * time of its header). What it cannot see: which node sent a
 * response and how the bytes are split into signals. The written file is a
 * draft with a comment that lists what to check.
 */

#ifndef LDF_WRITER_H
#define LDF_WRITER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lin_usb_protocol.h"

#define LDF_CAPTURE_IDENTIFIER_COUNT 64U
#define LDF_CAPTURE_SEQUENCE_LENGTH  1024U  /* last frames kept to find the schedule */
#define LDF_CAPTURE_MAXIMUM_CYCLE    64U    /* longest schedule cycle looked for */

struct ldf_capture_frame {
	bool seen;                   /* a header with this identifier was on the bus */
	bool answered;               /* at least one response with a valid checksum */
	uint8_t length;              /* length of the last valid response */
	uint8_t data[8];             /* data of the last valid response */
	unsigned long enhanced_count;
	unsigned long classic_count;
	unsigned long frame_count;
	unsigned int first_seen_order; /* 0 for the first identifier seen, 1 for the next ... */
};

struct ldf_capture {
	struct ldf_capture_frame frames[LDF_CAPTURE_IDENTIFIER_COUNT];
	unsigned int identifiers_seen;
	unsigned long total_frames;
	/* Ring of the last frames: identifier and device time of the report */
	uint8_t sequence_identifiers[LDF_CAPTURE_SEQUENCE_LENGTH];
	uint32_t sequence_milliseconds[LDF_CAPTURE_SEQUENCE_LENGTH];
	size_t sequence_count; /* frames written into the ring in total */
};

/* Add one frame reported by the adapter (wakeups and sleep commands are ignored) */
void ldf_capture_add(struct ldf_capture *capture, const lin_usb_host_frame_t *frame);

/*
 * Write the draft LDF. Returns 0 on success; on failure -1 and a message in
 * error_text. summary_text gets one line about what was written.
 */
int ldf_capture_write(const struct ldf_capture *capture, const char *path, uint32_t bitrate,
		      char *summary_text, size_t summary_text_size, char *error_text,
		      size_t error_text_size);

#endif /* LDF_WRITER_H */
