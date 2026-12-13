/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * USB/IP server (protocol version 1.1.1, TCP port 3240) exporting one virtual
 * USB device: a full-speed gs_usb CAN adapter. Written from the USB/IP protocol
 * description of the Linux kernel (Documentation/usb/usbip_protocol.rst).
 *
 *   1. OP_REQ_DEVLIST  -> list with our one device (busid "1-1"), connection closed
 *   2. OP_REQ_IMPORT   -> device record, then the connection carries URBs:
 *        USBIP_CMD_SUBMIT -> USBIP_RET_SUBMIT
 *        USBIP_CMD_UNLINK -> USBIP_RET_UNLINK
 *   All USB/IP fields are big endian.
 *
 * Endpoints: EP0 control, EP 0x81 bulk IN (frames to the host), EP 0x02 bulk
 * OUT (frames from the host) — the candleLight layout the gs_usb driver knows.
 * Bulk IN URBs are kept pending until a frame is there for them.
 *
 * Identifiers are spelled out in full (project naming rule).
 */

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/socket.h>
#include <zephyr/sys/byteorder.h>

#include "gs_usb_device.h"
#include "usbip_server.h"

LOG_MODULE_REGISTER(app_usbip, LOG_LEVEL_INF);

/* ---- USB/IP protocol ---- */
#define USBIP_VERSION              0x0111u
#define USBIP_OP_REQUEST_DEVLIST   0x8005u
#define USBIP_OP_REPLY_DEVLIST     0x0005u
#define USBIP_OP_REQUEST_IMPORT    0x8003u
#define USBIP_OP_REPLY_IMPORT      0x0003u

#define USBIP_CMD_SUBMIT           1u
#define USBIP_CMD_UNLINK           2u
#define USBIP_RET_SUBMIT           3u
#define USBIP_RET_UNLINK           4u

#define USBIP_DIRECTION_OUT        0u
#define USBIP_DIRECTION_IN         1u

#define USBIP_HEADER_SIZE          48
#define USBIP_DEVICE_RECORD_SIZE   312

/* status values travel as Linux errno numbers, whatever the local libc uses */
#define LINUX_ERROR_PIPE           32      /* EPIPE: the request is stalled   */
#define LINUX_ERROR_CONNECTION_RESET 104   /* ECONNRESET: URB was unlinked    */

/* ---- our virtual device ---- */
#define EXPORTED_BUS_ID            "1-1"
#define EXPORTED_BUS_NUMBER        1u
#define EXPORTED_DEVICE_NUMBER     2u
#define USB_SPEED_FULL             2u

#define BULK_IN_ENDPOINT           1u      /* 0x81 */
#define BULK_OUT_ENDPOINT          2u      /* 0x02 */
#define BULK_MAX_PACKET_SIZE       64u

#define MAX_PENDING_IN_REQUESTS    40      /* Linux gs_usb keeps 30 RX URBs open */
#define TRANSFER_BUFFER_SIZE       512

static const uint8_t device_descriptor[18] = {
	18, 0x01,                          /* bLength, DEVICE                    */
	0x00, 0x02,                        /* bcdUSB 2.00 (no BOS requested)     */
	0x00, 0x00, 0x00,                  /* class / subclass / protocol: per interface */
	64,                                /* bMaxPacketSize0                    */
	(uint8_t)CONFIG_APP_USBIP_VENDOR_ID, (uint8_t)(CONFIG_APP_USBIP_VENDOR_ID >> 8),
	(uint8_t)CONFIG_APP_USBIP_PRODUCT_ID, (uint8_t)(CONFIG_APP_USBIP_PRODUCT_ID >> 8),
	0x00, 0x01,                        /* bcdDevice 1.00                     */
	1, 2, 3,                           /* manufacturer, product, serial strings */
	1,                                 /* bNumConfigurations                 */
};

static const uint8_t configuration_descriptor[32] = {
	/* configuration */
	9, 0x02, 32, 0,                    /* bLength, CONFIGURATION, wTotalLength */
	1, 1, 0,                           /* bNumInterfaces, bConfigurationValue, iConfiguration */
	0x80, 50,                          /* bus powered, 100 mA                */
	/* interface 0: vendor specific (gs_usb) */
	9, 0x04, 0, 0, 2, 0xFF, 0xFF, 0xFF, 0,
	/* endpoint 0x81 bulk IN */
	7, 0x05, 0x80 | BULK_IN_ENDPOINT, 0x02, BULK_MAX_PACKET_SIZE, 0, 0,
	/* endpoint 0x02 bulk OUT */
	7, 0x05, BULK_OUT_ENDPOINT, 0x02, BULK_MAX_PACKET_SIZE, 0, 0,
};

static const char *const string_texts[] = {
	NULL,                              /* index 0 = language list */
	"MULTI CANBRIDGE",
	"MULTI CANBRIDGE gs_usb (Wi-Fi, USB/IP)",
	"MB0001",
};

static volatile bool device_attached;

bool usbip_server_attached(void)
{
	return device_attached;
}

/* ---------------------------------------------------------------------------
 * Socket helpers
 * ------------------------------------------------------------------------- */

static bool receive_exact(int socket, uint8_t *buffer, size_t length)
{
	size_t done = 0;

	while (done < length) {
		ssize_t received = zsock_recv(socket, buffer + done, length - done, 0);

		if (received <= 0) {
			return false;
		}
		done += (size_t)received;
	}
	return true;
}

static bool send_all(int socket, const uint8_t *buffer, size_t length)
{
	size_t done = 0;

	while (done < length) {
		ssize_t sent = zsock_send(socket, buffer + done, length - done, 0);

		if (sent < 0) {
			if (errno == EAGAIN) {
				k_msleep(1);
				continue;
			}
			return false;
		}
		done += (size_t)sent;
	}
	return true;
}

/* ---------------------------------------------------------------------------
 * Device list / import phase
 * ------------------------------------------------------------------------- */

static void put_device_record(uint8_t *record)
{
	memset(record, 0, USBIP_DEVICE_RECORD_SIZE);
	strcpy((char *)&record[0], "/sys/devices/platform/multi_canbridge/usb1/" EXPORTED_BUS_ID);
	strcpy((char *)&record[256], EXPORTED_BUS_ID);
	sys_put_be32(EXPORTED_BUS_NUMBER, &record[288]);
	sys_put_be32(EXPORTED_DEVICE_NUMBER, &record[292]);
	sys_put_be32(USB_SPEED_FULL, &record[296]);
	sys_put_be16(CONFIG_APP_USBIP_VENDOR_ID, &record[300]);
	sys_put_be16(CONFIG_APP_USBIP_PRODUCT_ID, &record[302]);
	sys_put_be16(0x0100, &record[304]);          /* bcdDevice */
	record[306] = 0;                              /* bDeviceClass        */
	record[307] = 0;                              /* bDeviceSubClass     */
	record[308] = 0;                              /* bDeviceProtocol     */
	record[309] = 1;                              /* bConfigurationValue */
	record[310] = 1;                              /* bNumConfigurations  */
	record[311] = 1;                              /* bNumInterfaces      */
}

static void put_operation_header(uint8_t *header, uint16_t code, uint32_t status)
{
	sys_put_be16(USBIP_VERSION, &header[0]);
	sys_put_be16(code, &header[2]);
	sys_put_be32(status, &header[4]);
}

static void answer_device_list(int socket)
{
	uint8_t reply[8 + 4 + USBIP_DEVICE_RECORD_SIZE + 4];

	put_operation_header(reply, USBIP_OP_REPLY_DEVLIST, 0);
	sys_put_be32(1, &reply[8]);                   /* one exported device */
	put_device_record(&reply[12]);
	/* its one interface: class, subclass, protocol, padding */
	reply[12 + USBIP_DEVICE_RECORD_SIZE + 0] = 0xFF;
	reply[12 + USBIP_DEVICE_RECORD_SIZE + 1] = 0xFF;
	reply[12 + USBIP_DEVICE_RECORD_SIZE + 2] = 0xFF;
	reply[12 + USBIP_DEVICE_RECORD_SIZE + 3] = 0;
	(void)send_all(socket, reply, sizeof(reply));
}

/* Returns true when the device was imported and the URB phase starts. */
static bool answer_import(int socket)
{
	uint8_t bus_id[32];
	uint8_t reply[8 + USBIP_DEVICE_RECORD_SIZE];

	if (!receive_exact(socket, bus_id, sizeof(bus_id))) {
		return false;
	}
	bus_id[sizeof(bus_id) - 1] = '\0';

	if (strcmp((const char *)bus_id, EXPORTED_BUS_ID) != 0) {
		put_operation_header(reply, USBIP_OP_REPLY_IMPORT, 1);   /* no such device */
		(void)send_all(socket, reply, 8);
		return false;
	}

	put_operation_header(reply, USBIP_OP_REPLY_IMPORT, 0);
	put_device_record(&reply[8]);
	return send_all(socket, reply, sizeof(reply));
}

/* ---------------------------------------------------------------------------
 * URB phase
 * ------------------------------------------------------------------------- */

struct pending_in_request {
	uint32_t sequence_number;
	uint32_t length;
};

static struct pending_in_request pending_in_requests[MAX_PENDING_IN_REQUESTS];
static size_t pending_in_count;

static uint8_t transfer_buffer[TRANSFER_BUFFER_SIZE];

static bool send_return_submit(int socket, uint32_t sequence_number, int32_t status,
			       const uint8_t *data, uint32_t data_length)
{
	uint8_t header[USBIP_HEADER_SIZE] = {0};

	sys_put_be32(USBIP_RET_SUBMIT, &header[0]);
	sys_put_be32(sequence_number, &header[4]);
	/* devid, direction, ep: zero in replies */
	sys_put_be32((uint32_t)status, &header[20]);
	sys_put_be32(data_length, &header[24]);         /* actual_length */
	/* start_frame, number_of_packets, error_count, padding: zero */

	if (!send_all(socket, header, sizeof(header))) {
		return false;
	}
	return data_length == 0 || send_all(socket, data, data_length);
}

/* string descriptor: index 0 = supported languages, else UTF-16LE of the text */
static int build_string_descriptor(uint8_t index, uint8_t *buffer, size_t size)
{
	if (index == 0) {
		if (size < 4) {
			return -EINVAL;
		}
		buffer[0] = 4;
		buffer[1] = 0x03;
		buffer[2] = 0x09;                        /* 0x0409 English (US) */
		buffer[3] = 0x04;
		return 4;
	}
	if (index >= ARRAY_SIZE(string_texts)) {
		return -ENOENT;
	}

	const char *text = string_texts[index];
	size_t length = strlen(text);
	size_t total = 2 + 2 * length;

	if (total > size || total > 255) {
		return -EINVAL;
	}
	buffer[0] = (uint8_t)total;
	buffer[1] = 0x03;
	for (size_t character = 0; character < length; character++) {
		buffer[2 + 2 * character] = (uint8_t)text[character];
		buffer[3 + 2 * character] = 0;
	}
	return (int)total;
}

/* Handle a control transfer on EP0. Returns the number of IN bytes placed in
 * `transfer_buffer` (0 for OUT), or a negative value to stall. */
static int handle_control_request(const uint8_t *setup, const uint8_t *out_data,
				  uint32_t out_length)
{
	uint8_t request_type = setup[0];
	uint8_t request = setup[1];
	uint16_t value = sys_get_le16(&setup[2]);
	uint16_t requested_length = sys_get_le16(&setup[6]);
	bool direction_in = (request_type & 0x80) != 0;
	uint8_t type = (request_type >> 5) & 0x03;    /* 0 standard, 1 class, 2 vendor */
	size_t room = MIN((size_t)requested_length, sizeof(transfer_buffer));

	if (type == 2) {                              /* gs_usb vendor requests */
		if (direction_in) {
			int length = gs_usb_device_control_in(request, value, transfer_buffer, room);

			return length;
		}
		return gs_usb_device_control_out(request, value, out_data, out_length);
	}

	if (type != 0) {
		return -ENOTSUP;
	}

	switch (request) {
	case 0x06: {                                  /* GET_DESCRIPTOR */
		uint8_t descriptor_type = value >> 8;
		uint8_t descriptor_index = value & 0xFF;
		const uint8_t *source = NULL;
		size_t source_length = 0;

		if (descriptor_type == 0x01) {
			source = device_descriptor;
			source_length = sizeof(device_descriptor);
		} else if (descriptor_type == 0x02) {
			source = configuration_descriptor;
			source_length = sizeof(configuration_descriptor);
		} else if (descriptor_type == 0x03) {
			uint8_t string_buffer[80];
			int length = build_string_descriptor(descriptor_index, string_buffer,
							     sizeof(string_buffer));
			if (length < 0) {
				return length;
			}
			memcpy(transfer_buffer, string_buffer, MIN((size_t)length, room));
			return (int)MIN((size_t)length, room);
		} else {
			return -ENOTSUP;              /* qualifier, BOS, ...: full speed device */
		}
		memcpy(transfer_buffer, source, MIN(source_length, room));
		return (int)MIN(source_length, room);
	}

	case 0x00:                                    /* GET_STATUS */
		memset(transfer_buffer, 0, MIN((size_t)2, room));
		return (int)MIN((size_t)2, room);

	case 0x08:                                    /* GET_CONFIGURATION */
		if (room >= 1) {
			transfer_buffer[0] = 1;
		}
		return (int)MIN((size_t)1, room);

	case 0x0A:                                    /* GET_INTERFACE */
		if (room >= 1) {
			transfer_buffer[0] = 0;
		}
		return (int)MIN((size_t)1, room);

	case 0x01:                                    /* CLEAR_FEATURE (endpoint halt) */
	case 0x03:                                    /* SET_FEATURE */
	case 0x05:                                    /* SET_ADDRESS */
	case 0x09:                                    /* SET_CONFIGURATION */
	case 0x0B:                                    /* SET_INTERFACE */
		return 0;

	default:
		return -ENOTSUP;
	}
}

/* Read and handle one URB command. Returns false when the connection ends. */
static bool handle_urb_command(int socket)
{
	uint8_t header[USBIP_HEADER_SIZE];

	if (!receive_exact(socket, header, sizeof(header))) {
		return false;
	}

	uint32_t command = sys_get_be32(&header[0]);
	uint32_t sequence_number = sys_get_be32(&header[4]);
	uint32_t direction = sys_get_be32(&header[12]);
	uint32_t endpoint = sys_get_be32(&header[16]);

	if (command == USBIP_CMD_UNLINK) {
		uint32_t unlink_sequence_number = sys_get_be32(&header[20]);
		int32_t status = 0;                   /* 0 = it had already completed */

		for (size_t index = 0; index < pending_in_count; index++) {
			if (pending_in_requests[index].sequence_number == unlink_sequence_number) {
				memmove(&pending_in_requests[index], &pending_in_requests[index + 1],
					(pending_in_count - index - 1) * sizeof(pending_in_requests[0]));
				pending_in_count--;
				status = -LINUX_ERROR_CONNECTION_RESET;
				break;
			}
		}

		uint8_t reply[USBIP_HEADER_SIZE] = {0};

		sys_put_be32(USBIP_RET_UNLINK, &reply[0]);
		sys_put_be32(sequence_number, &reply[4]);
		sys_put_be32((uint32_t)status, &reply[20]);
		return send_all(socket, reply, sizeof(reply));
	}

	if (command != USBIP_CMD_SUBMIT) {
		LOG_WRN("USB/IP: unknown command %u", command);
		return false;
	}

	uint32_t transfer_length = sys_get_be32(&header[24]);
	const uint8_t *setup = &header[40];

	/* data that comes with an OUT transfer */
	uint32_t out_length = 0;

	if (direction == USBIP_DIRECTION_OUT && transfer_length > 0) {
		out_length = MIN(transfer_length, (uint32_t)sizeof(transfer_buffer));
		if (!receive_exact(socket, transfer_buffer, out_length)) {
			return false;
		}
		/* never expected, but keep the stream in step */
		for (uint32_t extra = out_length; extra < transfer_length; extra++) {
			uint8_t discard;

			if (!receive_exact(socket, &discard, 1)) {
				return false;
			}
		}
	}

	if (endpoint == 0) {
		uint8_t out_copy[64];
		uint32_t copy_length = MIN(out_length, (uint32_t)sizeof(out_copy));

		memcpy(out_copy, transfer_buffer, copy_length);
		int result = handle_control_request(setup, out_copy, copy_length);

		if (result < 0) {
			return send_return_submit(socket, sequence_number, -LINUX_ERROR_PIPE, NULL, 0);
		}
		if (direction == USBIP_DIRECTION_IN) {
			return send_return_submit(socket, sequence_number, 0, transfer_buffer,
						  (uint32_t)result);
		}
		return send_return_submit(socket, sequence_number, 0, NULL, 0);
	}

	if (endpoint == BULK_OUT_ENDPOINT && direction == USBIP_DIRECTION_OUT) {
		gs_usb_device_host_frame_out(transfer_buffer, out_length);
		/* OUT reply: actual_length = bytes taken, no data */
		uint8_t reply[USBIP_HEADER_SIZE] = {0};

		sys_put_be32(USBIP_RET_SUBMIT, &reply[0]);
		sys_put_be32(sequence_number, &reply[4]);
		sys_put_be32(out_length, &reply[24]);
		return send_all(socket, reply, sizeof(reply));
	}

	if (endpoint == BULK_IN_ENDPOINT && direction == USBIP_DIRECTION_IN) {
		if (pending_in_count < MAX_PENDING_IN_REQUESTS) {
			pending_in_requests[pending_in_count].sequence_number = sequence_number;
			pending_in_requests[pending_in_count].length = transfer_length;
			pending_in_count++;
			return true;                  /* answered when a frame is there */
		}
		return send_return_submit(socket, sequence_number, -LINUX_ERROR_PIPE, NULL, 0);
	}

	return send_return_submit(socket, sequence_number, -LINUX_ERROR_PIPE, NULL, 0);
}

/* Complete pending bulk IN requests with waiting frames (oldest first). */
static bool complete_pending_in_requests(int socket)
{
	uint8_t packet[GS_USB_DEVICE_HOST_FRAME_SIZE];

	while (pending_in_count > 0) {
		size_t length = gs_usb_device_next_in_packet(packet, sizeof(packet));

		if (length == 0) {
			break;
		}

		struct pending_in_request request = pending_in_requests[0];

		memmove(&pending_in_requests[0], &pending_in_requests[1],
			(pending_in_count - 1) * sizeof(pending_in_requests[0]));
		pending_in_count--;

		if (!send_return_submit(socket, request.sequence_number, 0, packet,
					(uint32_t)MIN((uint32_t)length, request.length))) {
			return false;
		}
	}
	return true;
}

static void serve_attached_device(int socket)
{
	int one = 1;

	(void)zsock_setsockopt(socket, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
	pending_in_count = 0;
	gs_usb_device_reset();
	device_attached = true;
	LOG_INF("USB/IP: device attached");

	for (;;) {
		struct zsock_pollfd poll_entry = {
			.fd = socket,
			.events = ZSOCK_POLLIN,
		};

		/* wake up at least every 5 ms to hand frames to waiting IN requests */
		int ready = zsock_poll(&poll_entry, 1, 5);

		if (ready < 0) {
			break;
		}
		if (ready > 0) {
			if (poll_entry.revents & (ZSOCK_POLLERR | ZSOCK_POLLHUP | ZSOCK_POLLNVAL)) {
				break;
			}
			if (!handle_urb_command(socket)) {
				break;
			}
		}
		if (!complete_pending_in_requests(socket)) {
			break;
		}
	}

	device_attached = false;
	pending_in_count = 0;
	gs_usb_device_reset();
	LOG_INF("USB/IP: device detached");
}

static void serve_connection(int socket)
{
	uint8_t header[8];

	if (!receive_exact(socket, header, sizeof(header))) {
		return;
	}

	uint16_t code = sys_get_be16(&header[2]);

	if (code == USBIP_OP_REQUEST_DEVLIST) {
		answer_device_list(socket);
	} else if (code == USBIP_OP_REQUEST_IMPORT) {
		if (answer_import(socket)) {
			serve_attached_device(socket);
		}
	} else {
		LOG_WRN("USB/IP: unknown operation 0x%04x", code);
	}
}

static void usbip_server_thread(void *arg1, void *arg2, void *arg3)
{
	ARG_UNUSED(arg1); ARG_UNUSED(arg2); ARG_UNUSED(arg3);

	int listen_socket = zsock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	int one = 1;
	struct sockaddr_in address = {
		.sin_family = AF_INET,
		.sin_port = htons(CONFIG_APP_USBIP_PORT),
		.sin_addr = { .s_addr = htonl(INADDR_ANY) },
	};

	if (listen_socket < 0) {
		LOG_ERR("USB/IP: socket failed (%d)", errno);
		return;
	}
	(void)zsock_setsockopt(listen_socket, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

	if (zsock_bind(listen_socket, (struct sockaddr *)&address, sizeof(address)) < 0 ||
	    zsock_listen(listen_socket, 1) < 0) {
		LOG_ERR("USB/IP: bind/listen on port %d failed (%d)", CONFIG_APP_USBIP_PORT, errno);
		(void)zsock_close(listen_socket);
		return;
	}
	LOG_INF("USB/IP server on TCP port %d (gs_usb %04x:%04x)", CONFIG_APP_USBIP_PORT,
		CONFIG_APP_USBIP_VENDOR_ID, CONFIG_APP_USBIP_PRODUCT_ID);

	for (;;) {
		int client_socket = zsock_accept(listen_socket, NULL, NULL);

		if (client_socket < 0) {
			k_msleep(100);
			continue;
		}
		serve_connection(client_socket);
		(void)zsock_close(client_socket);
	}
}

K_THREAD_STACK_DEFINE(usbip_server_stack, 4096);
static struct k_thread usbip_server_thread_data;

void usbip_server_start(void)
{
	k_thread_create(&usbip_server_thread_data, usbip_server_stack,
			K_THREAD_STACK_SIZEOF(usbip_server_stack), usbip_server_thread,
			NULL, NULL, NULL, K_PRIO_PREEMPT(12), 0, K_NO_WAIT);
	k_thread_name_set(&usbip_server_thread_data, "usbip_server");
}
