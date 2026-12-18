/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 Oleksii Mamontov <mamontov1@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 *
 * Minimal reader of LIN description files (LDF), shared by the lin-utils tools.
 *
 * Read: LIN_protocol_version, LIN_speed, Nodes, Signals (size, initial value,
 * publisher), Frames (identifier, publisher, length, signal offsets),
 * Schedule_tables (frame name + delay; MasterReq / SlaveResp).
 * Skipped: every other section (diagnostics, encoding types, node attributes...).
 */

#ifndef LDF_PARSER_H
#define LDF_PARSER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LDF_MAXIMUM_NAME_LENGTH     64U
#define LDF_MAXIMUM_SLAVES          16U
#define LDF_MAXIMUM_SIGNALS         512U
#define LDF_MAXIMUM_FRAMES          64U
#define LDF_MAXIMUM_FRAME_SIGNALS   64U
#define LDF_MAXIMUM_TABLES          16U
#define LDF_MAXIMUM_TABLE_ENTRIES   64U

struct ldf_signal {
	char name[LDF_MAXIMUM_NAME_LENGTH];
	char publisher[LDF_MAXIMUM_NAME_LENGTH];
	unsigned int size_bits;
	bool initial_is_array;          /* byte array signal: initial_bytes[] */
	uint64_t initial_value;         /* scalar signal */
	uint8_t initial_bytes[8];
	unsigned int initial_byte_count;
};

struct ldf_frame {
	char name[LDF_MAXIMUM_NAME_LENGTH];
	char publisher[LDF_MAXIMUM_NAME_LENGTH];
	uint8_t identifier;
	uint8_t length;
	uint8_t initial_data[8];        /* built from the initial values of the signals */
};

struct ldf_schedule_entry {
	unsigned int frame_index;       /* index into ldf_file.frames */
	uint16_t delay_milliseconds;
};

struct ldf_schedule_table {
	char name[LDF_MAXIMUM_NAME_LENGTH];
	struct ldf_schedule_entry entries[LDF_MAXIMUM_TABLE_ENTRIES];
	unsigned int entry_count;
};

struct ldf_file {
	char protocol_version[16];      /* "2.1", "1.3" ... */
	uint32_t bitrate;               /* bit/s, 0 when not given */
	char master[LDF_MAXIMUM_NAME_LENGTH];
	char slaves[LDF_MAXIMUM_SLAVES][LDF_MAXIMUM_NAME_LENGTH];
	unsigned int slave_count;
	struct ldf_signal signals[LDF_MAXIMUM_SIGNALS];
	unsigned int signal_count;
	struct ldf_frame frames[LDF_MAXIMUM_FRAMES];
	unsigned int frame_count;
	struct ldf_schedule_table tables[LDF_MAXIMUM_TABLES];
	unsigned int table_count;
};

/*
 * Read an LDF file. Returns 0 on success; on failure -1 and a message with the
 * line number in error_text.
 */
int ldf_load(const char *path, struct ldf_file *ldf, char *error_text, size_t error_text_size);

/* true when the protocol version is LIN 1.x (classic checksum) */
bool ldf_is_lin_1(const struct ldf_file *ldf);

bool ldf_is_master(const struct ldf_file *ldf, const char *node_name);
bool ldf_is_slave(const struct ldf_file *ldf, const char *node_name);

const struct ldf_frame *ldf_find_frame_by_identifier(const struct ldf_file *ldf,
						     uint8_t identifier);
const struct ldf_schedule_table *ldf_find_table(const struct ldf_file *ldf, const char *name);

/* Print the schedule tables and the slave nodes (help when -S / -N is missing) */
void ldf_print_summary(const struct ldf_file *ldf, const char *path);

#endif /* LDF_PARSER_H */
