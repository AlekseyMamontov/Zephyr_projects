/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 Oleksii Mamontov <mamontov1@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 *
 * Minimal LDF reader: a small tokenizer and one function per LDF section.
 */

#include "ldf_parser.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LDF_MAXIMUM_TOKEN_LENGTH 128U

/* Frame identifiers of the diagnostic frames */
#define LDF_MASTER_REQUEST_IDENTIFIER 0x3CU
#define LDF_SLAVE_RESPONSE_IDENTIFIER 0x3DU

enum token_type {
	TOKEN_END,
	TOKEN_WORD,   /* identifier or number: letters, digits, '_', '.' */
	TOKEN_STRING, /* "text" without the quotes */
	TOKEN_SYMBOL, /* one of { } ; : , = */
};

struct token {
	enum token_type type;
	char text[LDF_MAXIMUM_TOKEN_LENGTH];
	unsigned int line;
};

struct parser {
	const char *text;
	size_t position;
	unsigned int line;
	struct token current;
	char *error_text;
	size_t error_text_size;
	bool failed;
};

/* ------------------------------------------------------------------------- */
/* Tokenizer                                                                 */

static void parser_error(struct parser *parser, const char *format, ...)
{
	va_list arguments;
	int written;

	if (parser->failed) {
		return;
	}
	parser->failed = true;

	written = snprintf(parser->error_text, parser->error_text_size, "line %u: ",
			   parser->current.line);
	if (written < 0 || (size_t)written >= parser->error_text_size) {
		return;
	}

	va_start(arguments, format);
	vsnprintf(parser->error_text + written, parser->error_text_size - (size_t)written, format,
		  arguments);
	va_end(arguments);
}

static void skip_spaces_and_comments(struct parser *parser)
{
	const char *text = parser->text;

	for (;;) {
		char character = text[parser->position];

		if (character == '\n') {
			parser->line++;
			parser->position++;
		} else if (isspace((unsigned char)character)) {
			parser->position++;
		} else if (character == '/' && text[parser->position + 1] == '*') {
			parser->position += 2;
			while (text[parser->position] != '\0' &&
			       !(text[parser->position] == '*' && text[parser->position + 1] == '/')) {
				if (text[parser->position] == '\n') {
					parser->line++;
				}
				parser->position++;
			}
			if (text[parser->position] != '\0') {
				parser->position += 2;
			}
		} else if (character == '/' && text[parser->position + 1] == '/') {
			while (text[parser->position] != '\0' && text[parser->position] != '\n') {
				parser->position++;
			}
		} else {
			return;
		}
	}
}

static bool is_word_character(char character)
{
	return isalnum((unsigned char)character) || character == '_' || character == '.' ||
	       character == '-' || character == '+';
}

static void next_token(struct parser *parser)
{
	struct token *token = &parser->current;
	const char *text = parser->text;
	size_t length = 0;

	skip_spaces_and_comments(parser);
	token->line = parser->line;
	token->text[0] = '\0';

	if (text[parser->position] == '\0') {
		token->type = TOKEN_END;
		return;
	}

	if (text[parser->position] == '"') {
		parser->position++;
		while (text[parser->position] != '\0' && text[parser->position] != '"') {
			if (length + 1U < sizeof(token->text)) {
				token->text[length++] = text[parser->position];
			}
			parser->position++;
		}
		if (text[parser->position] == '"') {
			parser->position++;
		}
		token->text[length] = '\0';
		token->type = TOKEN_STRING;
		return;
	}

	if (is_word_character(text[parser->position])) {
		while (is_word_character(text[parser->position])) {
			if (length + 1U < sizeof(token->text)) {
				token->text[length++] = text[parser->position];
			}
			parser->position++;
		}
		token->text[length] = '\0';
		token->type = TOKEN_WORD;
		return;
	}

	token->text[0] = text[parser->position++];
	token->text[1] = '\0';
	token->type = TOKEN_SYMBOL;
}

static bool token_is_symbol(const struct parser *parser, char symbol)
{
	return parser->current.type == TOKEN_SYMBOL && parser->current.text[0] == symbol;
}

static bool expect_symbol(struct parser *parser, char symbol)
{
	if (!token_is_symbol(parser, symbol)) {
		parser_error(parser, "expected '%c', found '%s'", symbol, parser->current.text);
		return false;
	}
	next_token(parser);

	return true;
}

/* Copy the current word (identifier) and step over it */
static bool take_word(struct parser *parser, char *destination, size_t destination_size)
{
	if (parser->current.type != TOKEN_WORD) {
		parser_error(parser, "expected a name, found '%s'", parser->current.text);
		return false;
	}
	snprintf(destination, destination_size, "%s", parser->current.text);
	next_token(parser);

	return true;
}

/* Read the current word as an integer (decimal or 0x hex) and step over it */
static bool take_integer(struct parser *parser, uint64_t *value)
{
	char *end = NULL;

	if (parser->current.type != TOKEN_WORD) {
		parser_error(parser, "expected a number, found '%s'", parser->current.text);
		return false;
	}

	*value = strtoull(parser->current.text, &end, 0);
	if (end == parser->current.text || *end != '\0') {
		parser_error(parser, "'%s' is not a whole number", parser->current.text);
		return false;
	}
	next_token(parser);

	return true;
}

/* Skip up to and including the ';' that ends the current statement */
static void skip_statement(struct parser *parser)
{
	unsigned int depth = 0;

	while (parser->current.type != TOKEN_END) {
		if (token_is_symbol(parser, '{')) {
			depth++;
		} else if (token_is_symbol(parser, '}')) {
			if (depth == 0U) {
				return;
			}
			depth--;
		} else if (token_is_symbol(parser, ';') && depth == 0U) {
			next_token(parser);
			return;
		}
		next_token(parser);
	}
}

/* The current token is '{': skip the whole block with nested blocks */
static void skip_block(struct parser *parser)
{
	unsigned int depth = 0;

	do {
		if (token_is_symbol(parser, '{')) {
			depth++;
		} else if (token_is_symbol(parser, '}')) {
			depth--;
		}
		next_token(parser);
	} while (depth != 0U && parser->current.type != TOKEN_END);
}

/* ------------------------------------------------------------------------- */
/* Sections                                                                  */

/* Nodes { Master: name, time base, jitter; Slaves: a, b; } */
static void parse_nodes(struct parser *parser, struct ldf_file *ldf)
{
	char keyword[LDF_MAXIMUM_NAME_LENGTH];

	if (!expect_symbol(parser, '{')) {
		return;
	}

	while (!parser->failed && !token_is_symbol(parser, '}')) {
		if (!take_word(parser, keyword, sizeof(keyword)) || !expect_symbol(parser, ':')) {
			return;
		}

		if (strcmp(keyword, "Master") == 0) {
			if (!take_word(parser, ldf->master, sizeof(ldf->master))) {
				return;
			}
			skip_statement(parser); /* time base and jitter */
		} else if (strcmp(keyword, "Slaves") == 0) {
			while (parser->current.type == TOKEN_WORD) {
				if (ldf->slave_count >= LDF_MAXIMUM_SLAVES) {
					parser_error(parser, "more than %u slave nodes",
						     LDF_MAXIMUM_SLAVES);
					return;
				}
				(void)take_word(parser, ldf->slaves[ldf->slave_count],
						sizeof(ldf->slaves[0]));
				ldf->slave_count++;
				if (token_is_symbol(parser, ',')) {
					next_token(parser);
				}
			}
			if (!expect_symbol(parser, ';')) {
				return;
			}
		} else {
			skip_statement(parser);
		}
	}
	(void)expect_symbol(parser, '}');
}

/* Signals { name: size, initial value, publisher, subscriber ...; } */
static void parse_signals(struct parser *parser, struct ldf_file *ldf)
{
	if (!expect_symbol(parser, '{')) {
		return;
	}

	while (!parser->failed && !token_is_symbol(parser, '}')) {
		struct ldf_signal *signal;
		uint64_t size;

		if (ldf->signal_count >= LDF_MAXIMUM_SIGNALS) {
			parser_error(parser, "more than %u signals", LDF_MAXIMUM_SIGNALS);
			return;
		}
		signal = &ldf->signals[ldf->signal_count];
		memset(signal, 0, sizeof(*signal));

		if (!take_word(parser, signal->name, sizeof(signal->name)) ||
		    !expect_symbol(parser, ':') || !take_integer(parser, &size) ||
		    !expect_symbol(parser, ',')) {
			return;
		}
		if (size < 1U || size > 64U) {
			parser_error(parser, "signal %s: size %llu bits is not supported",
				     signal->name, (unsigned long long)size);
			return;
		}
		signal->size_bits = (unsigned int)size;

		if (token_is_symbol(parser, '{')) {
			/* Byte array: {0x01, 0x02, ...} */
			signal->initial_is_array = true;
			next_token(parser);
			while (!parser->failed && !token_is_symbol(parser, '}')) {
				uint64_t byte_value;

				if (!take_integer(parser, &byte_value)) {
					return;
				}
				if (signal->initial_byte_count < sizeof(signal->initial_bytes)) {
					signal->initial_bytes[signal->initial_byte_count++] =
						(uint8_t)byte_value;
				}
				if (token_is_symbol(parser, ',')) {
					next_token(parser);
				}
			}
			next_token(parser);
		} else if (!take_integer(parser, &signal->initial_value)) {
			return;
		}

		if (!expect_symbol(parser, ',') ||
		    !take_word(parser, signal->publisher, sizeof(signal->publisher))) {
			return;
		}
		skip_statement(parser); /* subscribers */
		ldf->signal_count++;
	}
	(void)expect_symbol(parser, '}');
}

static const struct ldf_signal *find_signal(const struct ldf_file *ldf, const char *name)
{
	for (unsigned int index = 0; index < ldf->signal_count; index++) {
		if (strcmp(ldf->signals[index].name, name) == 0) {
			return &ldf->signals[index];
		}
	}

	return NULL;
}

/* Put the initial value of a signal into the frame data, LSB first (LIN bit order) */
static void place_signal(uint8_t data[8], const struct ldf_signal *signal, unsigned int offset)
{
	for (unsigned int bit = 0; bit < signal->size_bits; bit++) {
		unsigned int position = offset + bit;
		bool value;

		if (position >= 64U) {
			return;
		}

		if (signal->initial_is_array) {
			unsigned int byte_index = bit / 8U;

			value = byte_index < signal->initial_byte_count &&
				((signal->initial_bytes[byte_index] >> (bit % 8U)) & 1U) != 0U;
		} else {
			value = ((signal->initial_value >> bit) & 1U) != 0U;
		}

		if (value) {
			data[position / 8U] |= (uint8_t)(1U << (position % 8U));
		} else {
			data[position / 8U] &= (uint8_t)~(1U << (position % 8U));
		}
	}
}

/* Frames { name: identifier, publisher, length { signal, offset; ... } } */
static void parse_frames(struct parser *parser, struct ldf_file *ldf)
{
	if (!expect_symbol(parser, '{')) {
		return;
	}

	while (!parser->failed && !token_is_symbol(parser, '}')) {
		struct ldf_frame *frame;
		uint64_t identifier;
		uint64_t length;

		if (ldf->frame_count >= LDF_MAXIMUM_FRAMES) {
			parser_error(parser, "more than %u frames", LDF_MAXIMUM_FRAMES);
			return;
		}
		frame = &ldf->frames[ldf->frame_count];
		memset(frame, 0, sizeof(*frame));
		/* Bits not covered by a signal are recessive (1) */
		memset(frame->initial_data, 0xFF, sizeof(frame->initial_data));

		if (!take_word(parser, frame->name, sizeof(frame->name)) ||
		    !expect_symbol(parser, ':') || !take_integer(parser, &identifier) ||
		    !expect_symbol(parser, ',') ||
		    !take_word(parser, frame->publisher, sizeof(frame->publisher)) ||
		    !expect_symbol(parser, ',') || !take_integer(parser, &length)) {
			return;
		}
		if (identifier > 0x3FU || length < 1U || length > 8U) {
			parser_error(parser, "frame %s: identifier 0..0x3F and length 1..8 needed",
				     frame->name);
			return;
		}
		frame->identifier = (uint8_t)identifier;
		frame->length = (uint8_t)length;

		if (!expect_symbol(parser, '{')) {
			return;
		}
		while (!parser->failed && !token_is_symbol(parser, '}')) {
			char signal_name[LDF_MAXIMUM_NAME_LENGTH];
			const struct ldf_signal *signal;
			uint64_t offset;

			if (!take_word(parser, signal_name, sizeof(signal_name)) ||
			    !expect_symbol(parser, ',') || !take_integer(parser, &offset) ||
			    !expect_symbol(parser, ';')) {
				return;
			}
			signal = find_signal(ldf, signal_name);
			if (signal == NULL) {
				parser_error(parser, "frame %s: unknown signal %s", frame->name,
					     signal_name);
				return;
			}
			place_signal(frame->initial_data, signal, (unsigned int)offset);
		}
		next_token(parser);
		ldf->frame_count++;
	}
	(void)expect_symbol(parser, '}');
}

/* Index of a frame by name; adds MasterReq / SlaveResp on first use */
static int find_or_add_frame(struct parser *parser, struct ldf_file *ldf, const char *name)
{
	struct ldf_frame *frame;
	bool master_request = strcmp(name, "MasterReq") == 0;

	for (unsigned int index = 0; index < ldf->frame_count; index++) {
		if (strcmp(ldf->frames[index].name, name) == 0) {
			return (int)index;
		}
	}

	if (!master_request && strcmp(name, "SlaveResp") != 0) {
		parser_error(parser, "schedule: unknown frame or unsupported command %s", name);
		return -1;
	}
	if (ldf->frame_count >= LDF_MAXIMUM_FRAMES) {
		parser_error(parser, "more than %u frames", LDF_MAXIMUM_FRAMES);
		return -1;
	}

	frame = &ldf->frames[ldf->frame_count];
	memset(frame, 0, sizeof(*frame));
	snprintf(frame->name, sizeof(frame->name), "%s", name);
	frame->length = 8U;
	if (master_request) {
		/* Diagnostic master request, data 00 FF ..: no command to any node */
		snprintf(frame->publisher, sizeof(frame->publisher), "%s", ldf->master);
		frame->identifier = LDF_MASTER_REQUEST_IDENTIFIER;
		memset(frame->initial_data, 0xFF, sizeof(frame->initial_data));
		frame->initial_data[0] = 0x00U;
	} else {
		/* Diagnostic slave response: answered by whichever slave was asked */
		snprintf(frame->publisher, sizeof(frame->publisher), "%s", "SlaveResp");
		frame->identifier = LDF_SLAVE_RESPONSE_IDENTIFIER;
	}

	return (int)ldf->frame_count++;
}

/* Schedule_tables { name { frame delay N ms; ... } } */
static void parse_schedule_tables(struct parser *parser, struct ldf_file *ldf)
{
	if (!expect_symbol(parser, '{')) {
		return;
	}

	while (!parser->failed && !token_is_symbol(parser, '}')) {
		struct ldf_schedule_table *table;

		if (ldf->table_count >= LDF_MAXIMUM_TABLES) {
			parser_error(parser, "more than %u schedule tables", LDF_MAXIMUM_TABLES);
			return;
		}
		table = &ldf->tables[ldf->table_count];
		memset(table, 0, sizeof(*table));

		if (!take_word(parser, table->name, sizeof(table->name)) ||
		    !expect_symbol(parser, '{')) {
			return;
		}

		while (!parser->failed && !token_is_symbol(parser, '}')) {
			char command[LDF_MAXIMUM_NAME_LENGTH];
			char word[LDF_MAXIMUM_NAME_LENGTH];
			uint64_t delay;
			int frame_index;

			if (!take_word(parser, command, sizeof(command))) {
				return;
			}
			if (token_is_symbol(parser, '{')) {
				/* AssignNAD { ... } and other node configuration commands */
				parser_error(parser, "schedule %s: command %s is not supported",
					     table->name, command);
				return;
			}
			frame_index = find_or_add_frame(parser, ldf, command);
			if (frame_index < 0) {
				return;
			}

			if (!take_word(parser, word, sizeof(word)) || strcmp(word, "delay") != 0) {
				parser_error(parser, "schedule %s: expected 'delay'", table->name);
				return;
			}
			if (!take_integer(parser, &delay)) {
				return;
			}
			if (parser->current.type == TOKEN_WORD) {
				next_token(parser); /* "ms" */
			}
			if (!expect_symbol(parser, ';')) {
				return;
			}
			if (delay < 1U || delay > 65535U) {
				parser_error(parser, "schedule %s: delay 1..65535 ms", table->name);
				return;
			}
			if (table->entry_count >= LDF_MAXIMUM_TABLE_ENTRIES) {
				parser_error(parser, "schedule %s: more than %u entries", table->name,
					     LDF_MAXIMUM_TABLE_ENTRIES);
				return;
			}

			table->entries[table->entry_count].frame_index = (unsigned int)frame_index;
			table->entries[table->entry_count].delay_milliseconds = (uint16_t)delay;
			table->entry_count++;
		}
		next_token(parser);
		ldf->table_count++;
	}
	(void)expect_symbol(parser, '}');
}

/* LIN_speed = 19.2 kbps; */
static void parse_speed(struct parser *parser, struct ldf_file *ldf)
{
	double kilobits = strtod(parser->current.text, NULL);

	if (parser->current.type != TOKEN_WORD || kilobits <= 0.0) {
		parser_error(parser, "bad LIN_speed '%s'", parser->current.text);
		return;
	}
	ldf->bitrate = (uint32_t)(kilobits * 1000.0 + 0.5);
	skip_statement(parser);
}

/* ------------------------------------------------------------------------- */
/* Public functions                                                          */

static char *read_whole_file(const char *path, char *error_text, size_t error_text_size)
{
	FILE *file = fopen(path, "rb");
	char *text;
	long size;

	if (file == NULL) {
		snprintf(error_text, error_text_size, "cannot open the file");
		return NULL;
	}

	if (fseek(file, 0, SEEK_END) != 0 || (size = ftell(file)) < 0 ||
	    fseek(file, 0, SEEK_SET) != 0) {
		snprintf(error_text, error_text_size, "cannot read the file");
		fclose(file);
		return NULL;
	}

	text = malloc((size_t)size + 1U);
	if (text == NULL || fread(text, 1, (size_t)size, file) != (size_t)size) {
		snprintf(error_text, error_text_size, "cannot read the file");
		free(text);
		fclose(file);
		return NULL;
	}
	text[size] = '\0';
	fclose(file);

	return text;
}

int ldf_load(const char *path, struct ldf_file *ldf, char *error_text, size_t error_text_size)
{
	struct parser parser = {
		.line = 1U,
		.error_text = error_text,
		.error_text_size = error_text_size,
	};

	memset(ldf, 0, sizeof(*ldf));
	error_text[0] = '\0';

	parser.text = read_whole_file(path, error_text, error_text_size);
	if (parser.text == NULL) {
		return -1;
	}

	next_token(&parser);
	while (!parser.failed && parser.current.type != TOKEN_END) {
		char keyword[LDF_MAXIMUM_TOKEN_LENGTH];

		if (parser.current.type != TOKEN_WORD) {
			parser_error(&parser, "unexpected '%s'", parser.current.text);
			break;
		}
		snprintf(keyword, sizeof(keyword), "%s", parser.current.text);
		next_token(&parser);

		if (token_is_symbol(&parser, '=')) {
			next_token(&parser);
			if (strcmp(keyword, "LIN_protocol_version") == 0) {
				snprintf(ldf->protocol_version, sizeof(ldf->protocol_version), "%.15s",
					 parser.current.text);
				skip_statement(&parser);
			} else if (strcmp(keyword, "LIN_speed") == 0) {
				parse_speed(&parser, ldf);
			} else {
				skip_statement(&parser);
			}
		} else if (token_is_symbol(&parser, '{')) {
			if (strcmp(keyword, "Nodes") == 0) {
				parse_nodes(&parser, ldf);
			} else if (strcmp(keyword, "Signals") == 0) {
				parse_signals(&parser, ldf);
			} else if (strcmp(keyword, "Frames") == 0) {
				parse_frames(&parser, ldf);
			} else if (strcmp(keyword, "Schedule_tables") == 0) {
				parse_schedule_tables(&parser, ldf);
			} else {
				skip_block(&parser);
			}
		} else {
			skip_statement(&parser); /* LIN_description_file; */
		}
	}

	free((void *)parser.text);

	if (!parser.failed && ldf->master[0] == '\0') {
		snprintf(error_text, error_text_size, "no Nodes section with a Master");
		return -1;
	}

	return parser.failed ? -1 : 0;
}

bool ldf_is_lin_1(const struct ldf_file *ldf)
{
	return ldf->protocol_version[0] == '1';
}

bool ldf_is_master(const struct ldf_file *ldf, const char *node_name)
{
	return strcmp(ldf->master, node_name) == 0;
}

bool ldf_is_slave(const struct ldf_file *ldf, const char *node_name)
{
	for (unsigned int index = 0; index < ldf->slave_count; index++) {
		if (strcmp(ldf->slaves[index], node_name) == 0) {
			return true;
		}
	}

	return false;
}

const struct ldf_frame *ldf_find_frame_by_identifier(const struct ldf_file *ldf,
						     uint8_t identifier)
{
	for (unsigned int index = 0; index < ldf->frame_count; index++) {
		if (ldf->frames[index].identifier == identifier) {
			return &ldf->frames[index];
		}
	}

	return NULL;
}

const struct ldf_schedule_table *ldf_find_table(const struct ldf_file *ldf, const char *name)
{
	for (unsigned int index = 0; index < ldf->table_count; index++) {
		if (strcmp(ldf->tables[index].name, name) == 0) {
			return &ldf->tables[index];
		}
	}

	return NULL;
}

void ldf_print_summary(const struct ldf_file *ldf, const char *path)
{
	fprintf(stderr, "%s: LIN %s, %u bit/s, master %s\n", path,
		ldf->protocol_version[0] != '\0' ? ldf->protocol_version : "?", ldf->bitrate,
		ldf->master);

	fprintf(stderr, "  schedule tables (-S):");
	for (unsigned int index = 0; index < ldf->table_count; index++) {
		fprintf(stderr, " %s(%u)", ldf->tables[index].name, ldf->tables[index].entry_count);
	}
	fprintf(stderr, "\n  slave nodes (-N):");
	for (unsigned int index = 0; index < ldf->slave_count; index++) {
		fprintf(stderr, " %s", ldf->slaves[index]);
	}
	fprintf(stderr, "\n");
}
