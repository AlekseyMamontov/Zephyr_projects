/*
 * Copyright (c) 2026 Oleksii Mamontov <mamontov1@gmail.com>
 * SPDX-License-Identifier: MIT
 *
 * Extensions of the lin_usb wire protocol (lin_usb_protocol.h), proposed to the
 * CANgaroo project. lin_usb_protocol.h stays an unmodified copy of the CANgaroo
 * file; everything new is here. All values are unused by the original protocol,
 * so a host that does not know them (CANgaroo today) sees no change.
 *
 * A host uses the new values only when DEVICE_CONFIG reports
 * LIN_USB_FEATURE_FRAME_DIRECTIONS.
 */
#pragma once

#include "lin_usb_protocol.h"

/* Device feature: directions 2 and 3 and LIN_USB_FLAG_IGNORE_UNKNOWN_FRAMES */
#define LIN_USB_FEATURE_FRAME_DIRECTIONS 0x0020u

/*
 * Bus config flag (lin_usb_bus_config_t.flags), slave role only: a header whose
 * identifier is not in the response table is ignored (not reported to the host),
 * as a LIN 2.x slave task does: "either publish a frame response or subscribe
 * to it (or ignore it)". Without the flag such headers are read with unknown
 * length and reported, like a monitor.
 */
#define LIN_USB_FLAG_IGNORE_UNKNOWN_FRAMES 0x04u

/*
 * lin_usb_schedule_entry_t.direction. 0 and 1 are the original values.
 *
 *   PUBLISHER                 the adapter sends the response (entry data)
 *   SUBSCRIBER                another node sends the response, dlc bytes
 *   DISABLED                  master: the slot is empty, only its time passes
 *                             (no header); slave: the header is ignored
 *   SUBSCRIBER_AUTO_LENGTH    another node sends the response, length unknown:
 *                             1..8 bytes, the end is the next break or the
 *                             timeout. Up to 7 bytes the checksum type is
 *                             detected, 8 bytes use the type of the LIN version
 */
#define LIN_USB_DIRECTION_PUBLISHER              0u
#define LIN_USB_DIRECTION_SUBSCRIBER             1u
#define LIN_USB_DIRECTION_DISABLED               2u
#define LIN_USB_DIRECTION_SUBSCRIBER_AUTO_LENGTH 3u
