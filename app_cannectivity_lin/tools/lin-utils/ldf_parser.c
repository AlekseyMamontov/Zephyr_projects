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
	const char *path;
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

/*
 * A rule of the LDF specification is broken, but the file can still be used
 * (for example a subscriber that is not in Nodes): a warning on stderr. Built with LDF_STRICT (cmake -DLDF_STRICT=ON) it is an
 * error and the file is not loaded.
 */
static void parser_error(struct parser *parser, const char *format, ...);

static bool parser_rule_broken(struct parser *parser, const char *format, ...)
{
	char message[160];
	va_list arguments;

	va_start(arguments, format);
	vsnprintf(message, sizeof(message), format, arguments);
	va_end(arguments);

#ifdef LDF_STRICT
	parser_error(parser, "%s", message);
	return false;
#else
	fprintf(stderr, "%s: line %u: warning: %s\n", parser->path,
		parser->current.line, message);
	return true;
#endif
}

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

/*
 * Read a slot length: "15 ms" or "15.5 ms" (real_or_integer) and step over it. The
 * adapter counts whole milliseconds, a part of a millisecond is rounded up (a slot
 * may be longer than asked, but not shorter than its frame).
 */
static bool take_delay(struct parser *parser, unsigned int *milliseconds)
{
	char *end = NULL;
	double value = strtod(parser->current.text, &end);

	if (parser->current.type != TOKEN_WORD || end == parser->current.text ||
	    (*end != '\0' && strcmp(end, "ms") != 0) || !(value > 0.0 && value <= 65535.0)) {
		parser_error(parser, "bad delay '%s': 1..65535 ms", parser->current.text);
		return false;
	}

	*milliseconds = (unsigned int)value;
	if ((double)*milliseconds < value) {
		(*milliseconds)++;
		fprintf(stderr, "%s: line %u: warning: delay %s ms rounded up to %u ms\n",
			parser->path, parser->current.line, parser->current.text, *milliseconds);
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

		/* ISO 17987:2025 renames the node types in the LDF */
		if (strcmp(keyword, "Master") == 0 || strcmp(keyword, "Commander") == 0) {
			if (!take_word(parser, ldf->master, sizeof(ldf->master))) {
				return;
			}
			skip_statement(parser); /* time base and jitter */
		} else if (strcmp(keyword, "Slaves") == 0 ||
			   strcmp(keyword, "Responders") == 0) {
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

/* Bit of a node in a node set (LDF_MASTER_NODE_BIT, 1 + slave index), -1 if unknown */
static int node_bit_of(const struct ldf_file *ldf, const char *node_name)
{
	if (strcmp(ldf->master, node_name) == 0) {
		return (int)LDF_MASTER_NODE_BIT;
	}
	for (unsigned int index = 0; index < ldf->slave_count; index++) {
		if (strcmp(ldf->slaves[index], node_name) == 0) {
			return (int)(index + 1U);
		}
	}

	return -1;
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
		/* Subscribers: they shall be nodes of the Nodes section (LIN 2.x LDF) */
		while (!parser->failed && token_is_symbol(parser, ',')) {
			char subscriber[LDF_MAXIMUM_NAME_LENGTH];
			int node_bit;

			next_token(parser);
			if (!take_word(parser, subscriber, sizeof(subscriber))) {
				return;
			}
			node_bit = node_bit_of(ldf, subscriber);
			if (node_bit < 0) {
				/* LIN 2.2A 9.2.3.1: subscribers shall exist in Nodes */
				if (!parser_rule_broken(parser,
							"signal %s: subscriber %s is not in Nodes, ignored",
							signal->name, subscriber)) {
					return;
				}
				continue;
			}
			signal->subscriber_nodes |= 1UL << node_bit;
		}
		if (!expect_symbol(parser, ';')) {
			return;
		}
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
		    !take_word(parser, frame->publisher, sizeof(frame->publisher))) {
			return;
		}
		if (token_is_symbol(parser, '{')) {
			/* LIN 1.3 / 2.0: no length given, bits 4 and 5 of the identifier set it */
			length = identifier < 0x20U ? 2U : identifier < 0x30U ? 4U : 8U;
		} else if (!expect_symbol(parser, ',') || !take_integer(parser, &length)) {
			return;
		}
		if (identifier > 0x3FU || length < 1U || length > 8U) {
			parser_error(parser, "frame %s: identifier 0..0x3F and length 1..8 needed",
				     frame->name);
			return;
		}
		frame->identifier = (uint8_t)identifier;
		frame->length = (uint8_t)length;

		/* LIN 2.2A 9.2.4.1. LIN 1.x files may list 0x3C..0x3F here */
		if (identifier > 59U && !ldf_is_lin_1(ldf) &&
		    !parser_rule_broken(parser, "frame %s: identifier 0x%02X is not 0..59",
					frame->name, (unsigned int)identifier)) {
			return;
		}
		if (ldf_find_frame_by_identifier(ldf, frame->identifier) != NULL &&
		    !parser_rule_broken(parser, "frame %s: identifier 0x%02X is already used",
					frame->name, (unsigned int)identifier)) {
			return;
		}
		if (node_bit_of(ldf, frame->publisher) < 0 &&
		    !parser_rule_broken(parser, "frame %s: publisher %s is not in Nodes",
					frame->name, frame->publisher)) {
			return;
		}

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
			if (offset + signal->size_bits > 8U * length &&
			    !parser_rule_broken(parser, "frame %s: signal %s does not fit in %u byte(s)",
						frame->name, signal_name, (unsigned int)length)) {
				return;
			}
			if (strcmp(signal->publisher, frame->publisher) != 0 &&
			    !parser_rule_broken(parser, "frame %s: signal %s has another publisher (%s)",
						frame->name, signal_name, signal->publisher)) {
				return;
			}
			if (offset >= 64U) {
				continue;
			}
			place_signal(frame->initial_data, signal, (unsigned int)offset);
			frame->subscriber_nodes |= signal->subscriber_nodes;
		}
		next_token(parser);
		ldf->frame_count++;
	}
	(void)expect_symbol(parser, '}');
}

/* Sporadic_frames / Event_triggered_frames { name: ...; }: only the names are needed */
static void parse_frame_groups(struct parser *parser, struct ldf_file *ldf,
			       enum ldf_entry_type type)
{
	if (!expect_symbol(parser, '{')) {
		return;
	}

	while (!parser->failed && !token_is_symbol(parser, '}')) {
		struct ldf_frame_group *group;

		if (ldf->frame_group_count >= LDF_MAXIMUM_FRAME_GROUPS) {
			parser_error(parser, "more than %u sporadic and event triggered frames",
				     LDF_MAXIMUM_FRAME_GROUPS);
			return;
		}
		group = &ldf->frame_groups[ldf->frame_group_count];
		if (!take_word(parser, group->name, sizeof(group->name)) ||
		    !expect_symbol(parser, ':')) {
			return;
		}
		group->type = type;
		ldf->frame_group_count++;
		skip_statement(parser);
	}
	(void)expect_symbol(parser, '}');
}

/* Type of a schedule entry that is a plain name */
static enum ldf_entry_type find_entry_type(const struct ldf_file *ldf, const char *name)
{
	for (unsigned int index = 0; index < ldf->frame_group_count; index++) {
		if (strcmp(ldf->frame_groups[index].name, name) == 0) {
			return ldf->frame_groups[index].type;
		}
	}

	return LDF_ENTRY_FRAME;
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
		parser_error(parser, "schedule: unknown frame %s", name);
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
		/*
		 * Diagnostic master request. The LDF gives no data, and a slot without a
		 * request is silent (LIN 2.2A 2.3.3.4). 00 FF .. is the go-to-sleep command!
		 */
		snprintf(frame->publisher, sizeof(frame->publisher), "%s", ldf->master);
		frame->identifier = LDF_MASTER_REQUEST_IDENTIFIER;
		memset(frame->initial_data, 0xFF, sizeof(frame->initial_data));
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
			unsigned int delay;
			enum ldf_entry_type type;
			int frame_index = 0;

			if (!take_word(parser, command, sizeof(command))) {
				return;
			}
			if (token_is_symbol(parser, '{')) {
				/* AssignNAD { ... } and other node configuration commands */
				type = LDF_ENTRY_COMMAND;
				skip_block(parser);
			} else {
				type = find_entry_type(ldf, command);
			}
			if (type == LDF_ENTRY_FRAME) {
				frame_index = find_or_add_frame(parser, ldf, command);
				if (frame_index < 0) {
					return;
				}
			}

			if (!take_word(parser, word, sizeof(word)) || strcmp(word, "delay") != 0) {
				parser_error(parser, "schedule %s: expected 'delay'", table->name);
				return;
			}
			if (!take_delay(parser, &delay)) {
				return;
			}
			if (parser->current.type == TOKEN_WORD) {
				next_token(parser); /* "ms" */
			}
			if (!expect_symbol(parser, ';')) {
				return;
			}
			if (table->entry_count >= LDF_MAXIMUM_TABLE_ENTRIES) {
				parser_error(parser, "schedule %s: more than %u entries", table->name,
					     LDF_MAXIMUM_TABLE_ENTRIES);
				return;
			}

			table->entries[table->entry_count].type = type;
			snprintf(table->entries[table->entry_count].name,
				 sizeof(table->entries[0].name), "%s", command);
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
		.path = path,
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
			} else if (strcmp(keyword, "Sporadic_frames") == 0) {
				parse_frame_groups(&parser, ldf, LDF_ENTRY_SPORADIC);
			} else if (strcmp(keyword, "Event_triggered_frames") == 0) {
				parse_frame_groups(&parser, ldf, LDF_ENTRY_EVENT_TRIGGERED);
			} else if (strcmp(keyword, "Schedule_tables") == 0) {
				parse_schedule_tables(&parser, ldf);
			} else {
				skip_block(&parser);
			}
		} else {
			if (strcmp(keyword, "LIN_sig_byte_order_big_endian") == 0) {
				/* Optional in ISO 17987, LIN 2.2A has only little-endian signals */
				fprintf(stderr,
					"%s: line %u: warning: big-endian signals (ISO 17987) are not "
					"supported, signals over a byte boundary will be wrong\n",
					parser.path, parser.current.line);
			}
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

bool ldf_node_subscribes_frame(const struct ldf_file *ldf, const struct ldf_frame *frame,
			       const char *node_name)
{
	int node_bit = node_bit_of(ldf, node_name);

	return node_bit >= 0 && (frame->subscriber_nodes & (1UL << node_bit)) != 0U;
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
