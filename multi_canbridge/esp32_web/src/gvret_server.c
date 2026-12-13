/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * GVRET over TCP server for SavvyCAN. Written from the protocol description
 * (docs/GVRET_PROTOCOL.md) and checked against SavvyCAN's own GVRET client
 * (connections/gvretserial.cpp); no code is taken from other implementations.
 *
 *   - one client at a time on TCP port CONFIG_APP_GVRET_PORT (SavvyCAN: 23)
 *   - host commands start with 0xF1; "E7 E7" switches to binary mode
 *   - every internal-bus frame is streamed as
 *       F1 00 time_us[4] id[4] (length | bus << 4) data[length] checksum
 *   - optional UDP discovery beacon (1C EF AC ED to port 17222) while idle
 *
 * Identifiers are spelled out in full (project naming rule).
 */

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/socket.h>

#include "gvret_server.h"

LOG_MODULE_REGISTER(app_gvret, LOG_LEVEL_INF);

#define GVRET_START_BYTE            0xF1u
#define GVRET_BINARY_MODE_BYTE      0xE7u
#define GVRET_DISCOVERY_PORT        17222
#define FIRMWARE_BUILD_NUMBER       100       /* shown by SavvyCAN as "build" */
#define EXTERNAL_BUS_BITRATE        500000u   /* until channel speed is a node command */

#define STREAM_QUEUE_LENGTH         256       /* frames waiting for Wi-Fi */
#define TRANSMIT_BUFFER_SIZE        1400      /* about one TCP segment */
#define RECEIVE_BUFFER_SIZE         128

/* GVRET command bytes (the byte after 0xF1) */
enum gvret_command {
	GVRET_COMMAND_FRAME              = 0x00,
	GVRET_COMMAND_TIME_SYNC          = 0x01,
	GVRET_COMMAND_DIGITAL_INPUTS     = 0x02,
	GVRET_COMMAND_ANALOG_INPUTS      = 0x03,
	GVRET_COMMAND_SET_DIGITAL_OUTPUT = 0x04,
	GVRET_COMMAND_SETUP_BUSES        = 0x05,
	GVRET_COMMAND_GET_BUS_PARAMETERS = 0x06,
	GVRET_COMMAND_DEVICE_INFORMATION = 0x07,
	GVRET_COMMAND_SINGLE_WIRE_MODE   = 0x08,
	GVRET_COMMAND_KEEPALIVE          = 0x09,
	GVRET_COMMAND_SYSTEM_TYPE        = 0x0A,
	GVRET_COMMAND_ECHO_FRAME         = 0x0B,
	GVRET_COMMAND_NUMBER_OF_BUSES    = 0x0C,
	GVRET_COMMAND_GET_EXTENDED_BUSES = 0x0D,
	GVRET_COMMAND_SET_EXTENDED_BUSES = 0x0E,
	GVRET_COMMAND_FD_FRAME           = 0x14,
	GVRET_COMMAND_GET_FD_SETTINGS    = 0x16,
};

struct stream_frame {
	uint32_t time_us;
	uint32_t identifier;
	bool extended_id;
	uint8_t bus;
	uint8_t data_length;
	uint8_t data[8];
};

K_MSGQ_DEFINE(stream_queue, sizeof(struct stream_frame), STREAM_QUEUE_LENGTH, 4);

static volatile bool client_connected;
static volatile bool streaming_enabled = IS_ENABLED(CONFIG_APP_GVRET_STREAM_AT_START);
static volatile uint32_t frames_sent;
static volatile uint32_t frames_dropped;
static volatile uint32_t host_frames_ignored;

/* ---------------------------------------------------------------------------
 * Feeding the stream (called from the CAN receive interrupt)
 * ------------------------------------------------------------------------- */

static uint32_t time_in_microseconds(void)
{
	return (uint32_t)k_cyc_to_us_floor64(k_cycle_get_64());   /* wraps after ~71 min */
}

void gvret_server_set_streaming(bool enabled)
{
	if (enabled && !streaming_enabled) {
		k_msgq_purge(&stream_queue);   /* start clean, no frames from before */
	}
	streaming_enabled = enabled;
}

bool gvret_server_streaming_enabled(void)
{
	return streaming_enabled;
}

void gvret_server_offer_frame(uint32_t identifier, bool extended_id,
			      const uint8_t *data, uint8_t data_length, uint8_t bus)
{
	if (!client_connected || !streaming_enabled) {
		return;
	}

	struct stream_frame frame = {
		.time_us = time_in_microseconds(),
		.identifier = identifier,
		.extended_id = extended_id,
		.bus = bus < GVRET_BUS_COUNT ? bus : GVRET_BUS_INTERNAL,
		.data_length = MIN(data_length, 8),
	};

	memcpy(frame.data, data, frame.data_length);
	if (k_msgq_put(&stream_queue, &frame, K_NO_WAIT) != 0) {
		frames_dropped++;
	}
}

void gvret_server_get_statistics(struct gvret_server_statistics *statistics)
{
	statistics->client_connected = client_connected;
	statistics->streaming_enabled = streaming_enabled;
	statistics->frames_sent = frames_sent;
	statistics->frames_dropped = frames_dropped;
	statistics->host_frames_ignored = host_frames_ignored;
}

/* ---------------------------------------------------------------------------
 * Output buffer
 * ------------------------------------------------------------------------- */

static uint8_t transmit_buffer[TRANSMIT_BUFFER_SIZE];
static size_t transmit_length;

static void put_byte(uint8_t value)
{
	if (transmit_length < sizeof(transmit_buffer)) {
		transmit_buffer[transmit_length++] = value;
	}
}

static void put_uint32(uint32_t value)
{
	put_byte((uint8_t)value);
	put_byte((uint8_t)(value >> 8));
	put_byte((uint8_t)(value >> 16));
	put_byte((uint8_t)(value >> 24));
}

/* Send the whole output buffer. Returns false when the client is gone. */
static bool flush_transmit_buffer(int client_socket)
{
	size_t offset = 0;

	while (offset < transmit_length) {
		ssize_t sent = zsock_send(client_socket, transmit_buffer + offset,
					  transmit_length - offset, 0);
		if (sent < 0) {
			if (errno == EAGAIN) {
				k_msleep(2);
				continue;
			}
			return false;
		}
		offset += (size_t)sent;
	}
	transmit_length = 0;
	return true;
}

static void put_stream_frame(const struct stream_frame *frame)
{
	size_t frame_start = transmit_length;
	uint32_t identifier = frame->identifier | (frame->extended_id ? (1u << 31) : 0u);

	put_byte(GVRET_START_BYTE);
	put_byte(GVRET_COMMAND_FRAME);
	put_uint32(frame->time_us);
	put_uint32(identifier);
	put_byte((uint8_t)(frame->data_length | (frame->bus << 4)));
	for (uint8_t byte = 0; byte < frame->data_length; byte++) {
		put_byte(frame->data[byte]);
	}

	/* XOR checksum over the frame (SavvyCAN does not check it, but keep it right) */
	uint8_t checksum = 0;

	for (size_t index = frame_start; index < transmit_length; index++) {
		checksum ^= transmit_buffer[index];
	}
	put_byte(checksum);
}

/* ---------------------------------------------------------------------------
 * Host command parser
 * ------------------------------------------------------------------------- */

enum parser_state {
	PARSER_IDLE,              /* waiting for 0xF1 */
	PARSER_COMMAND,           /* next byte is the command */
	PARSER_SKIP,              /* skipping a fixed number of argument bytes */
	PARSER_HOST_FRAME,        /* frame the host wants to transmit */
};

static enum parser_state parser_state = PARSER_IDLE;
static uint32_t bytes_to_skip;
static uint32_t host_frame_step;
static uint32_t host_frame_length;

static void answer_command(uint8_t command)
{
	switch (command) {
	case GVRET_COMMAND_TIME_SYNC:
		put_byte(GVRET_START_BYTE);
		put_byte(GVRET_COMMAND_TIME_SYNC);
		put_uint32(time_in_microseconds());
		break;

	case GVRET_COMMAND_DIGITAL_INPUTS:            /* no digital inputs on this board */
		put_byte(GVRET_START_BYTE);
		put_byte(GVRET_COMMAND_DIGITAL_INPUTS);
		put_byte(0);
		put_byte(0);
		break;

	case GVRET_COMMAND_ANALOG_INPUTS:             /* no analog inputs: 7 x 0 + checksum */
		put_byte(GVRET_START_BYTE);
		put_byte(GVRET_COMMAND_ANALOG_INPUTS);
		for (int index = 0; index < 15; index++) {
			put_byte(0);
		}
		break;

	case GVRET_COMMAND_GET_BUS_PARAMETERS:
		/* buses 0 and 1: enabled (bit0) and listen-only (bit4) — SavvyCAN cannot
		 * transmit through us yet, so it shows them as listen-only */
		put_byte(GVRET_START_BYTE);
		put_byte(GVRET_COMMAND_GET_BUS_PARAMETERS);
		put_byte(0x11);
		put_uint32(EXTERNAL_BUS_BITRATE);
		put_byte(0x11);
		put_uint32(EXTERNAL_BUS_BITRATE);
		break;

	case GVRET_COMMAND_DEVICE_INFORMATION:
		put_byte(GVRET_START_BYTE);
		put_byte(GVRET_COMMAND_DEVICE_INFORMATION);
		put_byte((uint8_t)FIRMWARE_BUILD_NUMBER);
		put_byte((uint8_t)(FIRMWARE_BUILD_NUMBER >> 8));
		put_byte(0x20);      /* EEPROM version */
		put_byte(0);         /* file type */
		put_byte(0);         /* auto log */
		put_byte(0);         /* single wire mode */
		break;

	case GVRET_COMMAND_KEEPALIVE:                 /* SavvyCAN's connection check */
		put_byte(GVRET_START_BYTE);
		put_byte(GVRET_COMMAND_KEEPALIVE);
		put_byte(0xDE);
		put_byte(0xAD);
		break;

	case GVRET_COMMAND_NUMBER_OF_BUSES:
		put_byte(GVRET_START_BYTE);
		put_byte(GVRET_COMMAND_NUMBER_OF_BUSES);
		put_byte(GVRET_BUS_COUNT);
		break;

	case GVRET_COMMAND_GET_EXTENDED_BUSES:        /* no single-wire CAN, no LIN: 15 zeros */
		put_byte(GVRET_START_BYTE);
		put_byte(GVRET_COMMAND_GET_EXTENDED_BUSES);
		for (int index = 0; index < 15; index++) {
			put_byte(0);
		}
		break;

	case GVRET_COMMAND_GET_FD_SETTINGS:           /* classic CAN only: report no FD buses */
		put_byte(GVRET_START_BYTE);
		put_byte(GVRET_COMMAND_GET_FD_SETTINGS);
		put_byte(0);
		break;

	default:
		break;
	}
}

/* Number of argument bytes that follow a command without an answer.
 * The trailing 0 SavvyCAN appends is skipped by the idle state anyway. */
static uint32_t argument_bytes_of(uint8_t command)
{
	switch (command) {
	case GVRET_COMMAND_SET_DIGITAL_OUTPUT: return 1;
	case GVRET_COMMAND_SETUP_BUSES:        return 8;    /* bus speeds: ignored for now */
	case GVRET_COMMAND_SINGLE_WIRE_MODE:   return 1;
	case GVRET_COMMAND_SYSTEM_TYPE:        return 1;
	case GVRET_COMMAND_SET_EXTENDED_BUSES: return 12;
	default:                               return 0;
	}
}

static void parse_host_byte(uint8_t value)
{
	switch (parser_state) {
	case PARSER_IDLE:
		if (value == GVRET_START_BYTE) {
			parser_state = PARSER_COMMAND;
		}
		/* GVRET_BINARY_MODE_BYTE and any padding are simply ignored:
		 * this server always talks binary */
		break;

	case PARSER_COMMAND:
		if (value == GVRET_COMMAND_FRAME || value == GVRET_COMMAND_ECHO_FRAME ||
		    value == GVRET_COMMAND_FD_FRAME) {
			parser_state = PARSER_HOST_FRAME;
			host_frame_step = 0;
			host_frame_length = 0;
		} else if (argument_bytes_of(value) > 0) {
			bytes_to_skip = argument_bytes_of(value);
			parser_state = PARSER_SKIP;
		} else {
			answer_command(value);
			parser_state = PARSER_IDLE;
		}
		break;

	case PARSER_SKIP:
		if (--bytes_to_skip == 0) {
			parser_state = PARSER_IDLE;
		}
		break;

	case PARSER_HOST_FRAME:
		/* id[4] bus[1] length[1] data[length]: consumed so the parser stays in
		 * step; transmitting into an external channel comes later */
		if (host_frame_step == 5) {
			host_frame_length = value & 0x7Fu;        /* FD frames: bit7 = BRS */
		}
		host_frame_step++;
		if (host_frame_step >= 6 && host_frame_step >= 6 + host_frame_length) {
			host_frames_ignored++;
			parser_state = PARSER_IDLE;
		}
		break;
	}
}

/* ---------------------------------------------------------------------------
 * Discovery beacon and server thread
 * ------------------------------------------------------------------------- */

static int discovery_socket = -1;

static void send_discovery_beacon(void)
{
	if (!IS_ENABLED(CONFIG_APP_GVRET_DISCOVERY)) {
		return;
	}
	if (discovery_socket < 0) {
		discovery_socket = zsock_socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
		if (discovery_socket < 0) {
			return;
		}
	}

	static const uint8_t beacon[4] = { 0x1C, 0xEF, 0xAC, 0xED };
	struct sockaddr_in destination = {
		.sin_family = AF_INET,
		.sin_port = htons(GVRET_DISCOVERY_PORT),
	};

	/* directed broadcast of the access-point network */
	if (zsock_inet_pton(AF_INET, CONFIG_APP_GVRET_DISCOVERY_ADDRESS,
			    &destination.sin_addr) == 1) {
		(void)zsock_sendto(discovery_socket, beacon, sizeof(beacon), 0,
				   (struct sockaddr *)&destination, sizeof(destination));
	}
}

static void serve_client(int client_socket)
{
	uint8_t receive_buffer[RECEIVE_BUFFER_SIZE];
	struct stream_frame frame;
	int one = 1;

	(void)zsock_setsockopt(client_socket, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

	parser_state = PARSER_IDLE;
	transmit_length = 0;
	k_msgq_purge(&stream_queue);
	client_connected = true;
	LOG_INF("GVRET client connected");

	for (;;) {
		struct zsock_pollfd poll_entry = {
			.fd = client_socket,
			.events = ZSOCK_POLLIN,
		};

		/* wake up at least every 10 ms to push queued frames */
		int ready = zsock_poll(&poll_entry, 1, 10);

		if (ready < 0) {
			break;
		}
		if (ready > 0) {
			if (poll_entry.revents & (ZSOCK_POLLERR | ZSOCK_POLLHUP | ZSOCK_POLLNVAL)) {
				break;
			}
			ssize_t received = zsock_recv(client_socket, receive_buffer,
						      sizeof(receive_buffer), 0);
			if (received <= 0) {
				break;                          /* client closed */
			}
			for (ssize_t index = 0; index < received; index++) {
				parse_host_byte(receive_buffer[index]);
			}
		}

		/* move queued frames into the output buffer, one TCP segment at a time */
		while (transmit_length + 32 <= sizeof(transmit_buffer) &&
		       k_msgq_get(&stream_queue, &frame, K_NO_WAIT) == 0) {
			put_stream_frame(&frame);
			frames_sent++;
		}

		if (transmit_length > 0 && !flush_transmit_buffer(client_socket)) {
			break;
		}
	}

	client_connected = false;
	(void)zsock_close(client_socket);
	LOG_INF("GVRET client disconnected");
}

static void gvret_server_thread(void *arg1, void *arg2, void *arg3)
{
	ARG_UNUSED(arg1); ARG_UNUSED(arg2); ARG_UNUSED(arg3);

	int listen_socket = zsock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	int one = 1;
	struct sockaddr_in address = {
		.sin_family = AF_INET,
		.sin_port = htons(CONFIG_APP_GVRET_PORT),
		.sin_addr = { .s_addr = htonl(INADDR_ANY) },
	};

	if (listen_socket < 0) {
		LOG_ERR("GVRET: socket failed (%d)", errno);
		return;
	}
	(void)zsock_setsockopt(listen_socket, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

	if (zsock_bind(listen_socket, (struct sockaddr *)&address, sizeof(address)) < 0 ||
	    zsock_listen(listen_socket, 1) < 0) {
		LOG_ERR("GVRET: bind/listen on port %d failed (%d)", CONFIG_APP_GVRET_PORT, errno);
		(void)zsock_close(listen_socket);
		return;
	}
	LOG_INF("GVRET server on TCP port %d", CONFIG_APP_GVRET_PORT);

	for (;;) {
		struct zsock_pollfd poll_entry = {
			.fd = listen_socket,
			.events = ZSOCK_POLLIN,
		};

		/* while nobody is connected, announce ourselves once per second */
		if (zsock_poll(&poll_entry, 1, 1000) <= 0) {
			send_discovery_beacon();
			continue;
		}

		int client_socket = zsock_accept(listen_socket, NULL, NULL);

		if (client_socket >= 0) {
			serve_client(client_socket);
		}
	}
}

K_THREAD_STACK_DEFINE(gvret_server_stack, 3072);
static struct k_thread gvret_server_thread_data;

void gvret_server_start(void)
{
	k_thread_create(&gvret_server_thread_data, gvret_server_stack,
			K_THREAD_STACK_SIZEOF(gvret_server_stack), gvret_server_thread,
			NULL, NULL, NULL, K_PRIO_PREEMPT(12), 0, K_NO_WAIT);
	k_thread_name_set(&gvret_server_thread_data, "gvret_server");
}
