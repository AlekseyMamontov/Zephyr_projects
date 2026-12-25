/*
 * Copyright (c) 2026 Oleksii Mamontov <mamontov1@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 *
 * linscan: find the frame identifiers a LIN device answers.
 *
 * The adapter is the commander. It sends the header of every identifier and
 * reads a response of unknown length (1..8 bytes), no data is written to the
 * device. The bus is listened to first: with another commander on it a scan
 * would only disturb the traffic.
 */

#include <endian.h>
#include <getopt.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lin_usb_host.h"

/* 0x3C / 0x3D are diagnostic frames, 0x3E / 0x3F are reserved (LIN 2.2A 2.3.1.3) */
#define LAST_SIGNAL_IDENTIFIER          0x3BU
#define IDENTIFIER_COUNT                (LAST_SIGNAL_IDENTIFIER + 1U)
#define READ_TIMEOUT_MILLISECONDS       50U
#define LISTEN_MILLISECONDS             500U
#define ANSWER_TIMEOUT_MILLISECONDS     1000U
/* Period of the last slot of a table: the scan stops long before it */
#define LAST_SLOT_MILLISECONDS          60000U
#define DEFAULT_PASS_COUNT              3U
#define MAXIMUM_PASS_COUNT              100U

struct program_options {
	bool list_adapters;
	bool skip_listening;
	unsigned int adapter_index;
	uint8_t channel;
	uint32_t bitrate;
	unsigned int pass_count;
	uint8_t first_identifier;
	uint8_t last_identifier;
};

struct scan_result {
	unsigned int answer_count;      /* responses with a correct checksum */
	unsigned int error_count;       /* responses with an error */
	bool data_changed;
	bool enhanced_checksum;
	uint8_t length;
	uint8_t data[8];
	uint8_t error_length;           /* length of the last response with an error */
};

static volatile sig_atomic_t stop_requested;

static void handle_stop_signal(int signal_number)
{
	(void)signal_number;
	stop_requested = 1;
}

static void print_usage(const char *program_name)
{
	fprintf(stderr,
		"Usage: %s [options]\n"
		"\n"
		"Find the frame identifiers a LIN device answers. The adapter sends only\n"
		"headers, as the commander of the bus; no data is written to the device.\n"
		"\n"
		"  -l          list the connected LIN adapters and exit\n"
		"  -a INDEX    adapter index from -l (default 0)\n"
		"  -c CHANNEL  LIN channel of the adapter (default 0)\n"
		"  -b BITRATE  bus bitrate in bit/s (default 19200)\n"
		"  -i ID[-ID]  identifiers to scan, in hex (default 00-3B)\n"
		"  -n COUNT    how many times to ask each identifier (default %u)\n"
		"  -F          do not listen for another commander before the scan\n"
		"  -h          this help\n"
		"\n"
		"The exit code is 0 when at least one identifier was answered.\n",
		program_name, DEFAULT_PASS_COUNT);
}

static bool parse_identifier_range(const char *text, struct program_options *options)
{
	char *end = NULL;
	unsigned long first = strtoul(text, &end, 16);
	unsigned long last = first;

	if (end != text && *end == '-') {
		const char *second = end + 1;

		last = strtoul(second, &end, 16);
		if (end == second) {
			return false;
		}
	}
	if (end == text || *end != '\0' || first > last || last > LAST_SIGNAL_IDENTIFIER) {
		return false;
	}
	options->first_identifier = (uint8_t)first;
	options->last_identifier = (uint8_t)last;

	return true;
}

/* 1 = options are fine, 0 = help was asked for, -1 = error */
static int parse_options(int argument_count, char **arguments, struct program_options *options)
{
	int option;

	memset(options, 0, sizeof(*options));
	options->bitrate = 19200U;
	options->pass_count = DEFAULT_PASS_COUNT;
	options->last_identifier = LAST_SIGNAL_IDENTIFIER;

	while ((option = getopt(argument_count, arguments, "la:c:b:i:n:Fh")) != -1) {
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
				fprintf(stderr, "linscan: bitrate must be 1000..20000 bit/s\n");
				return -1;
			}
			break;
		case 'i':
			if (!parse_identifier_range(optarg, options)) {
				fprintf(stderr, "linscan: bad range '%s': use 00-3B or 21\n", optarg);
				return -1;
			}
			break;
		case 'n':
			options->pass_count = (unsigned int)strtoul(optarg, NULL, 0);
			if (options->pass_count < 1U || options->pass_count > MAXIMUM_PASS_COUNT) {
				fprintf(stderr, "linscan: count must be 1..%u\n", MAXIMUM_PASS_COUNT);
				return -1;
			}
			break;
		case 'F':
			options->skip_listening = true;
			break;
		case 'h':
			print_usage(arguments[0]);
			return 0;
		default:
			print_usage(arguments[0]);
			return -1;
		}
	}
	if (optind < argument_count) {
		print_usage(arguments[0]);
		return -1;
	}

	return 1;
}

/* Slot for a response of 8 bytes: TFrame_Maximum plus the margin of the firmware */
static uint16_t slot_milliseconds(uint32_t bitrate)
{
	const uint32_t frame_bits = 34U + 10U * 9U;

	return (uint16_t)(frame_bits * 1400U / bitrate + 5U);
}

/* 0 = the bus is free, 1 = somebody sends headers, -1 = error */
static int listen_for_commander(struct lin_adapter *adapter, const struct program_options *options)
{
	int traffic = 0;

	if (lin_channel_configure(adapter, options->channel, options->bitrate, LIN_USB_VERSION_2_2A,
				  LIN_CHANNEL_ROLE_MONITOR, "linscan") != 0 ||
	    lin_channel_start(adapter, options->channel, 0U, "linscan") != 0) {
		return -1;
	}

	for (unsigned int waited = 0; waited < LISTEN_MILLISECONDS && !stop_requested;
	     waited += READ_TIMEOUT_MILLISECONDS) {
		lin_usb_host_frame_t frame;
		int result = lin_channel_read_frame(adapter, options->channel, &frame,
						    READ_TIMEOUT_MILLISECONDS);

		if (result < 0) {
			fprintf(stderr, "linscan: read failed: %s\n", libusb_strerror(result));
			return -1;
		}
		if (result > 0 && (frame.flags & LIN_USB_FRAME_FLAG_WAKEUP) == 0U) {
			traffic = 1;
			break;
		}
	}
	lin_channel_stop(adapter, options->channel);

	return traffic;
}

static void store_report(struct scan_result *result, const lin_usb_host_frame_t *frame)
{
	uint8_t length = frame->dlc > 8U ? 8U : frame->dlc;

	if ((frame->flags & LIN_USB_FRAME_FLAG_RESPONDED) == 0U) {
		return;
	}
	if ((frame->flags & LIN_USB_FRAME_FLAG_ERROR) != 0U) {
		result->error_count++;
		result->error_length = length;
		return;
	}

	if (result->answer_count != 0U &&
	    (result->length != length || memcmp(result->data, frame->data, length) != 0)) {
		result->data_changed = true;
	}
	result->answer_count++;
	result->length = length;
	result->enhanced_checksum = (frame->flags & LIN_USB_FRAME_FLAG_ENHANCED_CS) != 0U;
	memcpy(result->data, frame->data, length);
}

/* Ask every identifier of the list once: one schedule table, run once */
static int scan_table(struct lin_adapter *adapter, const struct program_options *options,
		      uint8_t lin_version, const uint8_t *identifiers, unsigned int count,
		      struct scan_result *results)
{
	unsigned int reported = 0;
	unsigned int quiet_milliseconds = 0;
	unsigned int answer_timeout =
		ANSWER_TIMEOUT_MILLISECONDS + 2U * slot_milliseconds(options->bitrate);

	/* A new bus configuration clears the tables of the adapter */
	if (lin_channel_configure(adapter, options->channel, options->bitrate, lin_version,
				  LIN_CHANNEL_ROLE_COMMANDER, "linscan") != 0) {
		return -1;
	}

	for (unsigned int index = 0; index < count; index++) {
		lin_usb_schedule_entry_t entry = {
			.lin_id = identifiers[index],
			.direction = LIN_USB_DIRECTION_SUBSCRIBER_AUTO_LENGTH,
			.period_ms = htole16(index + 1U < count ? slot_milliseconds(options->bitrate)
								: LAST_SLOT_MILLISECONDS),
		};

		if (lin_channel_set_entry(adapter, options->channel, (uint8_t)index, &entry,
					  "linscan") != 0) {
			return -1;
		}
	}
	if (lin_channel_start(adapter, options->channel, (uint8_t)count, "linscan") != 0) {
		return -1;
	}

	while (reported < count && !stop_requested) {
		lin_usb_host_frame_t frame;
		int result = lin_channel_read_frame(adapter, options->channel, &frame,
						    READ_TIMEOUT_MILLISECONDS);
		uint8_t identifier;

		if (result < 0) {
			fprintf(stderr, "linscan: read failed: %s\n", libusb_strerror(result));
			return -1;
		}
		if (result == 0) {
			quiet_milliseconds += READ_TIMEOUT_MILLISECONDS;
			if (quiet_milliseconds >= answer_timeout) {
				fprintf(stderr, "linscan: no report from the adapter\n");
				return -1;
			}
			continue;
		}
		if ((frame.flags & LIN_USB_FRAME_FLAG_WAKEUP) != 0U) {
			continue;
		}

		quiet_milliseconds = 0;
		reported++;
		identifier = frame.lin_id & LIN_IDENTIFIER_MASK;
		if (identifier < IDENTIFIER_COUNT) {
			store_report(&results[identifier], &frame);
		}
	}
	lin_channel_stop(adapter, options->channel);

	return 0;
}

/* Ask a list of identifiers, in as many tables as the adapter needs */
static int scan_identifiers(struct lin_adapter *adapter, const struct program_options *options,
			    uint8_t lin_version, const uint8_t *identifiers, unsigned int count,
			    unsigned int table_size, struct scan_result *results)
{
	for (unsigned int first = 0; first < count && !stop_requested; first += table_size) {
		unsigned int part = count - first < table_size ? count - first : table_size;

		if (scan_table(adapter, options, lin_version, &identifiers[first], part,
			       results) != 0) {
			return -1;
		}
	}

	return 0;
}

static int scan(struct lin_adapter *adapter, const struct program_options *options,
		unsigned int table_size, struct scan_result *results)
{
	uint8_t identifiers[IDENTIFIER_COUNT];
	unsigned int count = 0;

	for (unsigned int identifier = options->first_identifier;
	     identifier <= options->last_identifier; identifier++) {
		identifiers[count++] = (uint8_t)identifier;
	}
	for (unsigned int pass = 0; pass < options->pass_count; pass++) {
		if (scan_identifiers(adapter, options, LIN_USB_VERSION_2_2A, identifiers, count,
				     table_size, results) != 0) {
			return -1;
		}
	}

	/*
	 * The adapter detects the checksum type of up to 7 bytes; 8 bytes are checked
	 * with the type of the LIN version. Ask those again with the classic checksum.
	 */
	count = 0;
	for (unsigned int identifier = options->first_identifier;
	     identifier <= options->last_identifier; identifier++) {
		if (results[identifier].answer_count == 0U &&
		    results[identifier].error_count != 0U &&
		    results[identifier].error_length == 8U) {
			identifiers[count++] = (uint8_t)identifier;
		}
	}
	for (unsigned int pass = 0; count != 0U && pass < options->pass_count; pass++) {
		if (scan_identifiers(adapter, options, LIN_USB_VERSION_1_3, identifiers, count,
				     table_size, results) != 0) {
			return -1;
		}
	}

	return 0;
}

static unsigned int print_results(const struct program_options *options,
				  const struct scan_result *results)
{
	unsigned int found = 0;

	for (unsigned int identifier = options->first_identifier;
	     identifier <= options->last_identifier; identifier++) {
		const struct scan_result *result = &results[identifier];

		if (result->answer_count == 0U && result->error_count == 0U) {
			continue;
		}
		if (found++ == 0U) {
			printf("  ID  PID  LEN  DATA                     CHECKSUM  ANSWERS\n");
		}

		printf("  %02X   %02X  ", identifier, lin_protected_identifier((uint8_t)identifier));
		if (result->answer_count == 0U) {
			printf("[?]  answers, but every response has an error (%u)\n",
			       result->error_count);
			continue;
		}
		printf("[%u] ", result->length);
		for (unsigned int index = 0; index < 8U; index++) {
			if (index < result->length) {
				printf(" %02X", result->data[index]);
			} else {
				printf("   ");
			}
		}
		printf("  %-8s  %u", result->enhanced_checksum ? "enhanced" : "classic",
		       result->answer_count);
		if (result->error_count != 0U && result->length != 8U) {
			printf(", errors %u", result->error_count);
		}
		printf("%s\n", result->data_changed ? "  data changes" : "");
	}

	return found;
}

int main(int argument_count, char **arguments)
{
	static struct scan_result results[IDENTIFIER_COUNT];
	struct program_options options;
	struct lin_adapter adapter;
	uint32_t features = 0U;
	unsigned int table_size = 0U;
	unsigned int found;
	int exit_code = EXIT_FAILURE;
	int parsed = parse_options(argument_count, arguments, &options);

	if (parsed <= 0) {
		return parsed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
	}

	if (lin_adapter_initialize(&adapter, "linscan") != 0) {
		return EXIT_FAILURE;
	}
	if (options.list_adapters) {
		(void)lin_adapter_list(&adapter);
		lin_adapter_close(&adapter);
		return EXIT_SUCCESS;
	}

	signal(SIGINT, handle_stop_signal);
	signal(SIGTERM, handle_stop_signal);

	if (lin_adapter_open(&adapter, options.adapter_index, "linscan") != 0) {
		goto cleanup;
	}
	if (lin_adapter_read_device_config(&adapter, options.channel, &features, &table_size) != 0) {
		fprintf(stderr, "linscan: cannot read the configuration of the adapter\n");
		goto cleanup;
	}
	if ((features & LIN_USB_FEATURE_FRAME_DIRECTIONS) == 0U) {
		fprintf(stderr, "linscan: the adapter firmware cannot read responses of unknown "
				"length: update the firmware\n");
		goto cleanup;
	}

	if (!options.skip_listening) {
		int traffic = listen_for_commander(&adapter, &options);

		if (traffic < 0) {
			goto cleanup;
		}
		if (traffic > 0) {
			fprintf(stderr, "linscan: the bus already has a commander: use lindump -T, or "
					"disconnect it (-F scans anyway)\n");
			goto cleanup;
		}
	}

	fprintf(stderr, "linscan: identifiers %02X-%02X on lin%u, %u bit/s, %u pass(es)\n",
		options.first_identifier, options.last_identifier, options.channel, options.bitrate,
		options.pass_count);
	if (scan(&adapter, &options, table_size, results) != 0) {
		goto cleanup;
	}

	found = print_results(&options, results);
	if (found == 0U) {
		fprintf(stderr, "linscan: nobody answered (12 V, LIN wire, bitrate?)\n");
	} else {
		printf("%u identifier(s) answered%s\n", found,
		       stop_requested ? ", the scan was interrupted" : "");
		exit_code = EXIT_SUCCESS;
	}

cleanup:
	if (adapter.interface_claimed) {
		lin_channel_stop(&adapter, options.channel);
	}
	lin_adapter_close(&adapter);

	return exit_code;
}
