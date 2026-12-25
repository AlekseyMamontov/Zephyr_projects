/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 Oleksii Mamontov <mamontov1@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 *
 * linctl - information and bus control of a lin_usb adapter.
 *
 *   linctl info     firmware, channels, schedule tables, bitrates, bus state
 *   linctl sleep    master: send the go-to-sleep command (0x3C 00 FF FF ..)
 *   linctl wakeup   send a wakeup pulse to wake the bus
 *   linctl stop     stop the channel (after a program was killed)
 */

#include <endian.h>
#include <getopt.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lin_usb_host.h"

#define REPORT_TIMEOUT_MILLISECONDS 1000U
#define READ_TIMEOUT_MILLISECONDS   100U

struct program_options {
	bool list_adapters;
	unsigned int adapter_index;
	uint8_t channel;
	uint32_t bitrate;
	const char *command;
};

static void print_usage(const char *program_name)
{
	fprintf(stderr,
		"Usage: %s [options] COMMAND\n"
		"\n"
		"Commands:\n"
		"  info     firmware version, channels, schedule tables, bitrates, bus state\n"
		"  sleep    as master send the go-to-sleep command (0x3C 00 FF FF FF FF FF FF FF)\n"
		"  wakeup   send a wakeup pulse to the bus\n"
		"  stop     stop the channel\n"
		"\n"
		"Options:\n"
		"  -l          list the connected LIN adapters and exit\n"
		"  -a INDEX    adapter index from -l (default 0)\n"
		"  -c CHANNEL  LIN channel of the adapter (default 0)\n"
		"  -b BITRATE  bus bitrate in bit/s for sleep/wakeup (default 19200)\n"
		"  -h          this help\n",
		program_name);
}

static bool parse_options(int argument_count, char **arguments, struct program_options *options)
{
	int option;

	memset(options, 0, sizeof(*options));
	options->bitrate = 19200U;

	while ((option = getopt(argument_count, arguments, "la:c:b:h")) != -1) {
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
				fprintf(stderr, "linctl: bitrate must be 1000..20000 bit/s\n");
				return false;
			}
			break;
		default:
			return false;
		}
	}

	if (options->list_adapters) {
		return true;
	}
	if (optind + 1 != argument_count) {
		return false;
	}
	options->command = arguments[optind];

	return true;
}

static const char *bus_state_name(uint8_t state)
{
	switch (state) {
	case LIN_USB_BUS_STATE_OK:
		return "ok";
	case LIN_USB_BUS_STATE_BUS_OFF:
		return "bus off";
	case LIN_USB_BUS_STATE_PASSIVE:
		return "passive";
	case LIN_USB_BUS_STATE_ERROR:
		return "error";
	case LIN_USB_BUS_STATE_STOPPED:
		return "stopped";
	case LIN_USB_BUS_STATE_SLEEPING:
		return "sleeping";
	default:
		return "unknown";
	}
}

static void print_bitrates(uint8_t supported)
{
	static const struct {
		uint8_t flag;
		const char *name;
	} bitrates[] = {
		{LIN_USB_BAUD_1200, "1200"},   {LIN_USB_BAUD_2400, "2400"},
		{LIN_USB_BAUD_4800, "4800"},   {LIN_USB_BAUD_9600, "9600"},
		{LIN_USB_BAUD_10417, "10417"}, {LIN_USB_BAUD_19200, "19200"},
		{LIN_USB_BAUD_20000, "20000"},
	};

	for (size_t index = 0; index < sizeof(bitrates) / sizeof(bitrates[0]); index++) {
		if (supported & bitrates[index].flag) {
			printf(" %s", bitrates[index].name);
		}
	}
}

static void print_features(uint32_t features)
{
	static const struct {
		uint32_t flag;
		const char *name;
	} feature_names[] = {
		{LIN_USB_FEATURE_SCHEDULING, "scheduling"},
		{LIN_USB_FEATURE_TIMESTAMP, "timestamp"},
		{LIN_USB_FEATURE_CUSTOM_BAUDRATE, "custom-bitrate"},
		{LIN_USB_FEATURE_BUS_STATE, "bus-state"},
		{LIN_USB_FEATURE_LISTEN_ONLY, "listen-only"},
		{LIN_USB_FEATURE_FRAME_DIRECTIONS, "frame-directions"},
	};

	for (size_t index = 0; index < sizeof(feature_names) / sizeof(feature_names[0]); index++) {
		if (features & feature_names[index].flag) {
			printf(" %s", feature_names[index].name);
		}
	}
}

static int command_information(struct lin_adapter *adapter, uint8_t channel)
{
	lin_usb_device_config_t configuration = {0};
	lin_usb_bus_state_t state = {0};
	uint32_t device_time = 0;
	uint32_t software_version;
	int result;

	result = lin_adapter_control_in(adapter, LIN_USB_BREQ_DEVICE_CONFIG, channel,
					&configuration, sizeof(configuration));
	if (result != 0) {
		fprintf(stderr, "linctl: device configuration request failed: %s\n",
			libusb_strerror(result));
		return -1;
	}

	software_version = le32toh(configuration.sw_version);
	printf("firmware:        %u.%u.%u\n", (software_version >> 16) & 0xFFU,
	       (software_version >> 8) & 0xFFU, software_version & 0xFFU);
	printf("hardware:        %u\n", le32toh(configuration.hw_version));
	printf("LIN channels:    %u\n", configuration.icount + 1U);
	printf("schedule tables: %u x %u entries\n", configuration.schedule_tables,
	       configuration.schedule_entries);
	printf("bitrates:       ");
	print_bitrates(configuration.supported_baudrates);
	printf(" bit/s\n");
	printf("features:       ");
	print_features(le32toh(configuration.features));
	printf("\n");

	if (lin_adapter_control_in(adapter, LIN_USB_BREQ_TIMESTAMP, channel, &device_time,
				   sizeof(device_time)) == 0) {
		uint32_t seconds = le32toh(device_time) / 1000U;

		printf("device uptime:   %u:%02u:%02u\n", seconds / 3600U, (seconds / 60U) % 60U,
		       seconds % 60U);
	}

	if (lin_adapter_control_in(adapter, LIN_USB_BREQ_BUS_STATE, channel, &state,
				   sizeof(state)) == 0) {
		printf("lin%u state:      %s, %u frame(s) dropped\n", channel,
		       bus_state_name(state.state), le16toh(state.dropped));
	}

	return 0;
}

static int send_sleep_wakeup(struct lin_adapter *adapter, uint8_t channel, uint8_t command)
{
	lin_usb_sleep_wakeup_t request = {.command = command};
	int result = lin_adapter_control_out(adapter, LIN_USB_BREQ_SLEEP_WAKEUP, channel, &request,
					     sizeof(request));

	if (result != 0) {
		fprintf(stderr, "linctl: sleep/wakeup request rejected: %s\n",
			libusb_strerror(result));
		return -1;
	}

	return 0;
}

/* Wait for the report of the sleep command or of the wakeup pulse */
static int wait_for_report(struct lin_adapter *adapter, uint8_t channel, uint8_t wanted_flag)
{
	for (unsigned int waited = 0; waited < REPORT_TIMEOUT_MILLISECONDS;
	     waited += READ_TIMEOUT_MILLISECONDS) {
		lin_usb_host_frame_t frame;
		int result = lin_channel_read_frame(adapter, channel, &frame,
						    READ_TIMEOUT_MILLISECONDS);

		if (result < 0) {
			fprintf(stderr, "linctl: read failed: %s\n", libusb_strerror(result));
			return -1;
		}
		if (result == 0 || (frame.flags & wanted_flag) == 0U) {
			continue;
		}

		lin_print_frame(&frame, false);
		printf("\n");

		return (frame.flags & LIN_USB_FRAME_FLAG_ERROR) ? -1 : 0;
	}

	fprintf(stderr, "linctl: no report from the adapter (bus powered?)\n");

	return -1;
}

static int command_sleep(struct lin_adapter *adapter, const struct program_options *options)
{
	/* Master with an empty schedule: only the sleep command is sent */
	if (lin_channel_configure(adapter, options->channel, options->bitrate,
				  LIN_USB_VERSION_2_2A, LIN_CHANNEL_ROLE_COMMANDER, "linctl") != 0 ||
	    lin_channel_start(adapter, options->channel, 0U, "linctl") != 0 ||
	    send_sleep_wakeup(adapter, options->channel, 0U) != 0) {
		return -1;
	}

	return wait_for_report(adapter, options->channel, LIN_USB_FRAME_FLAG_SLEEP);
}

static int command_wakeup(struct lin_adapter *adapter, const struct program_options *options)
{
	/* Monitor: the adapter sends only the wakeup pulse, no headers */
	if (lin_channel_configure(adapter, options->channel, options->bitrate,
				  LIN_USB_VERSION_2_2A, LIN_CHANNEL_ROLE_MONITOR, "linctl") != 0 ||
	    lin_channel_start(adapter, options->channel, 0U, "linctl") != 0 ||
	    send_sleep_wakeup(adapter, options->channel, 1U) != 0) {
		return -1;
	}

	return wait_for_report(adapter, options->channel, LIN_USB_FRAME_FLAG_WAKEUP);
}

int main(int argument_count, char **arguments)
{
	struct program_options options;
	struct lin_adapter adapter;
	int result = -1;

	if (!parse_options(argument_count, arguments, &options)) {
		print_usage(arguments[0]);
		return EXIT_FAILURE;
	}

	if (lin_adapter_initialize(&adapter, "linctl") != 0) {
		return EXIT_FAILURE;
	}

	if (options.list_adapters) {
		(void)lin_adapter_list(&adapter);
		lin_adapter_close(&adapter);
		return EXIT_SUCCESS;
	}

	if (strcmp(options.command, "info") != 0 && strcmp(options.command, "sleep") != 0 &&
	    strcmp(options.command, "wakeup") != 0 && strcmp(options.command, "stop") != 0) {
		fprintf(stderr, "linctl: unknown command '%s'\n", options.command);
		print_usage(arguments[0]);
		lin_adapter_close(&adapter);
		return EXIT_FAILURE;
	}

	if (lin_adapter_open(&adapter, options.adapter_index, "linctl") == 0) {
		if (strcmp(options.command, "info") == 0) {
			result = command_information(&adapter, options.channel);
		} else if (strcmp(options.command, "sleep") == 0) {
			result = command_sleep(&adapter, &options);
		} else if (strcmp(options.command, "wakeup") == 0) {
			result = command_wakeup(&adapter, &options);
		} else {
			result = 0;
		}

		/* info leaves the channel as it was, the other commands stop it */
		if (strcmp(options.command, "info") != 0) {
			lin_channel_stop(&adapter, options.channel);
		}
	}

	lin_adapter_close(&adapter);

	return result == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
