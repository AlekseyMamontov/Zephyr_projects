/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * gs_usb device logic (transport independent). See gs_usb_device.h.
 *
 * Identifiers are spelled out in full (project naming rule).
 */

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>

#include "gs_usb_device.h"

LOG_MODULE_REGISTER(app_gs_usb, LOG_LEVEL_INF);

/* ---- gs_usb protocol constants (same values as the Linux gs_usb driver) ---- */
enum gs_usb_request {
	GS_USB_REQUEST_HOST_FORMAT   = 0,
	GS_USB_REQUEST_BITTIMING     = 1,
	GS_USB_REQUEST_MODE          = 2,
	GS_USB_REQUEST_BERR          = 3,
	GS_USB_REQUEST_BT_CONST      = 4,
	GS_USB_REQUEST_DEVICE_CONFIG = 5,
	GS_USB_REQUEST_TIMESTAMP     = 6,
	GS_USB_REQUEST_IDENTIFY      = 7,
};

#define GS_USB_CHANNEL_MODE_RESET        0u
#define GS_USB_CHANNEL_MODE_START        1u

#define GS_USB_FEATURE_LISTEN_ONLY       BIT(0)

#define GS_USB_ID_FLAG_REMOTE            BIT(30)
#define GS_USB_ID_FLAG_EXTENDED          BIT(31)
#define GS_USB_ECHO_ID_RECEIVED_FRAME    UINT32_MAX

#define GS_USB_SOFTWARE_VERSION          2u
#define GS_USB_HARDWARE_VERSION          1u
#define CHANNEL_COUNT                    1u

/* Bit-timing limits we report. The bit timing the host computes from them
 * only gives us the bitrate to display; the external channels are timed by
 * the STM32 nodes (fixed 500 kbit/s for now). 80 MHz = the nodes' FDCAN clock. */
#define REPORTED_CAN_CLOCK_HZ            80000000u

#define RECEIVE_QUEUE_LENGTH             256
#define ECHO_QUEUE_LENGTH                16

struct host_frame {
	uint8_t bytes[GS_USB_DEVICE_HOST_FRAME_SIZE];
};

K_MSGQ_DEFINE(receive_queue, sizeof(struct host_frame), RECEIVE_QUEUE_LENGTH, 4);
K_MSGQ_DEFINE(echo_queue, sizeof(struct host_frame), ECHO_QUEUE_LENGTH, 4);

static volatile bool channel_started;
static volatile uint32_t bitrate;
static volatile uint32_t frames_to_host;
static volatile uint32_t frames_dropped;
static volatile uint32_t host_frames_discarded;

/* ---------------------------------------------------------------------------
 * Host frame layout (little endian):
 *   0  echo_id[4]   4  can_id[4]   8  can_dlc   9  channel   10 flags   11 reserved
 *   12 data[8]
 * ------------------------------------------------------------------------- */

static void build_received_host_frame(struct host_frame *frame, uint32_t identifier,
				      bool extended_id, bool remote,
				      const uint8_t *data, uint8_t data_length)
{
	uint32_t can_id = identifier | (extended_id ? GS_USB_ID_FLAG_EXTENDED : 0u) |
			  (remote ? GS_USB_ID_FLAG_REMOTE : 0u);

	memset(frame, 0, sizeof(*frame));
	sys_put_le32(GS_USB_ECHO_ID_RECEIVED_FRAME, &frame->bytes[0]);
	sys_put_le32(can_id, &frame->bytes[4]);
	frame->bytes[8] = MIN(data_length, 8);
	frame->bytes[9] = 0;                       /* channel 0 */
	memcpy(&frame->bytes[12], data, MIN(data_length, 8));
}

void gs_usb_device_offer_frame(uint32_t identifier, bool extended_id, bool remote,
			       const uint8_t *data, uint8_t data_length)
{
	if (!channel_started) {
		return;
	}

	struct host_frame frame;

	build_received_host_frame(&frame, identifier, extended_id, remote, data, data_length);
	if (k_msgq_put(&receive_queue, &frame, K_NO_WAIT) != 0) {
		frames_dropped++;
	}
}

void gs_usb_device_host_frame_out(const uint8_t *data, size_t length)
{
	if (length < 12) {
		return;
	}

	/* Listen-only: the frame is discarded. The Linux driver keeps a limited
	 * number of frames in flight and waits for the echo of each (same
	 * echo_id); without echoes its transmit queue stops, so the echo is still
	 * returned. Real transmission comes with the injection command. */
	struct host_frame echo;

	memset(&echo, 0, sizeof(echo));
	memcpy(echo.bytes, data, MIN(length, sizeof(echo.bytes)));
	(void)k_msgq_put(&echo_queue, &echo, K_NO_WAIT);
	host_frames_discarded++;
}

size_t gs_usb_device_next_in_packet(uint8_t *buffer, size_t size)
{
	struct host_frame frame;

	if (size < GS_USB_DEVICE_HOST_FRAME_SIZE) {
		return 0;
	}
	if (k_msgq_get(&echo_queue, &frame, K_NO_WAIT) == 0 ||
	    k_msgq_get(&receive_queue, &frame, K_NO_WAIT) == 0) {
		memcpy(buffer, frame.bytes, GS_USB_DEVICE_HOST_FRAME_SIZE);
		if (sys_get_le32(&frame.bytes[0]) == GS_USB_ECHO_ID_RECEIVED_FRAME) {
			frames_to_host++;
		}
		return GS_USB_DEVICE_HOST_FRAME_SIZE;
	}
	return 0;
}

/* ---------------------------------------------------------------------------
 * Control requests
 * ------------------------------------------------------------------------- */

int gs_usb_device_control_in(uint8_t request, uint16_t value, uint8_t *buffer, size_t length)
{
	switch (request) {
	case GS_USB_REQUEST_DEVICE_CONFIG:
		/* reserved[3], number of channels MINUS ONE, software and hardware version */
		if (length < 12) {
			return -EINVAL;
		}
		memset(buffer, 0, 12);
		buffer[3] = CHANNEL_COUNT - 1u;
		sys_put_le32(GS_USB_SOFTWARE_VERSION, &buffer[4]);
		sys_put_le32(GS_USB_HARDWARE_VERSION, &buffer[8]);
		return 12;

	case GS_USB_REQUEST_BT_CONST:
		if (value >= CHANNEL_COUNT || length < 40) {
			return -EINVAL;
		}
		sys_put_le32(GS_USB_FEATURE_LISTEN_ONLY, &buffer[0]);   /* features      */
		sys_put_le32(REPORTED_CAN_CLOCK_HZ, &buffer[4]);        /* CAN clock     */
		sys_put_le32(1, &buffer[8]);                            /* tseg1 min     */
		sys_put_le32(256, &buffer[12]);                         /* tseg1 max     */
		sys_put_le32(1, &buffer[16]);                           /* tseg2 min     */
		sys_put_le32(128, &buffer[20]);                         /* tseg2 max     */
		sys_put_le32(128, &buffer[24]);                         /* sjw max       */
		sys_put_le32(1, &buffer[28]);                           /* brp min       */
		sys_put_le32(512, &buffer[32]);                         /* brp max       */
		sys_put_le32(1, &buffer[36]);                           /* brp increment */
		return 40;

	default:
		return -ENOTSUP;                    /* stall: not offered in the features */
	}
}

int gs_usb_device_control_out(uint8_t request, uint16_t value, const uint8_t *data,
			      size_t length)
{
	switch (request) {
	case GS_USB_REQUEST_HOST_FORMAT:
		/* 0x0000beef = little endian host; we only speak little endian */
		return 0;

	case GS_USB_REQUEST_BITTIMING: {
		/* prop_seg, phase_seg1, phase_seg2, sjw, brp (5 x uint32) */
		if (value >= CHANNEL_COUNT || length < 20) {
			return -EINVAL;
		}
		uint32_t propagation = sys_get_le32(&data[0]);
		uint32_t phase_one = sys_get_le32(&data[4]);
		uint32_t phase_two = sys_get_le32(&data[8]);
		uint32_t prescaler = sys_get_le32(&data[16]);
		uint32_t quanta = 1u + propagation + phase_one + phase_two;

		bitrate = (prescaler && quanta) ? REPORTED_CAN_CLOCK_HZ / (prescaler * quanta) : 0;
		LOG_INF("gs_usb: host bit timing -> %u bit/s (shown only, channels stay 500k)",
			bitrate);
		return 0;
	}

	case GS_USB_REQUEST_MODE:
		/* mode (reset / start), flags */
		if (value >= CHANNEL_COUNT || length < 8) {
			return -EINVAL;
		}
		if (sys_get_le32(&data[0]) == GS_USB_CHANNEL_MODE_START) {
			k_msgq_purge(&receive_queue);
			k_msgq_purge(&echo_queue);
			channel_started = true;
		} else {
			channel_started = false;
		}
		LOG_INF("gs_usb: channel %s", channel_started ? "started" : "stopped");
		return 0;

	case GS_USB_REQUEST_IDENTIFY:
		return 0;                           /* nothing to blink, accept */

	default:
		return -ENOTSUP;
	}
}

void gs_usb_device_reset(void)
{
	channel_started = false;
	k_msgq_purge(&receive_queue);
	k_msgq_purge(&echo_queue);
}

void gs_usb_device_get_statistics(struct gs_usb_device_statistics *statistics)
{
	statistics->channel_started = channel_started;
	statistics->bitrate = bitrate;
	statistics->frames_to_host = frames_to_host;
	statistics->frames_dropped = frames_dropped;
	statistics->host_frames_discarded = host_frames_discarded;
}
