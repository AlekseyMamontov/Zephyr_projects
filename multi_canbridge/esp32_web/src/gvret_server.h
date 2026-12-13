/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * GVRET over TCP: streams the internal-bus traffic of the MULTI CANBRIDGE to SavvyCAN
 * (SavvyCAN -> Connections -> Add new device connection -> Network (GVRET),
 * address of the board, port 23). Protocol notes: docs/GVRET_PROTOCOL.md.
 *
 * Bus numbers seen in SavvyCAN:
 *   0 = MCU1 channel A    1 = MCU1 channel B
 *   2 = MCU2 channel A    3 = MCU2 channel B
 *   4 = MCU3 channel A    5 = MCU3 channel B
 *   6 = internal bus itself (commands, replies, frames of unknown origin)
 *
 * Identifiers are spelled out in full (project naming rule).
 */

#ifndef GVRET_SERVER_H_
#define GVRET_SERVER_H_

#include <stdbool.h>
#include <stdint.h>

#define GVRET_BUS_COUNT          7
#define GVRET_BUS_INTERNAL       6

/* Start the TCP server thread (call once, after the network is up). */
void gvret_server_start(void);

/* Streaming on/off (the button at the top of the web page). While off, a
 * connected SavvyCAN still gets answers to its commands, but no frames. */
void gvret_server_set_streaming(bool enabled);
bool gvret_server_streaming_enabled(void);

/* Hand one frame to the stream. Safe in interrupt context; does nothing when
 * no client is connected or streaming is off. bus: 0..6 as listed above. */
void gvret_server_offer_frame(uint32_t identifier, bool extended_id,
			      const uint8_t *data, uint8_t data_length, uint8_t bus);

struct gvret_server_statistics {
	bool client_connected;
	bool streaming_enabled;
	uint32_t frames_sent;
	uint32_t frames_dropped;        /* stream queue full: Wi-Fi slower than the bus */
	uint32_t host_frames_ignored;   /* frames SavvyCAN asked to transmit (not yet supported) */
};

void gvret_server_get_statistics(struct gvret_server_statistics *statistics);

#endif /* GVRET_SERVER_H_ */
