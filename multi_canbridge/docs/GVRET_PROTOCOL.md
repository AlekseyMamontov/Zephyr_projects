# GVRET over TCP — reference for the MULTI CANBRIDGE ESP32 server

Source studied: WiCAN firmware (`wican-fw-main/main/gvret.c`, `comm_server.c`).
Used **as a protocol reference only** — `gvret.c` carries a GPL-3.0 header, so our
implementation is written from scratch (Apache-2.0), nothing is copied.

Client: SavvyCAN → "Add new device connection" → network (GVRET), IP of the board.

## Transport

| What | Value |
|---|---|
| TCP server | one client at a time; ESP32RET uses port **23**, WiCAN a configurable port |
| Discovery (optional) | UDP broadcast to `255.255.255.255:17222`, payload `1C EF AC ED`, about once per second |
| Byte order | little endian everywhere |

## What SavvyCAN itself expects (checked in SavvyCAN-QT6WIP/connections/gvretserial.cpp)

- TCP port is fixed: `connectToHost(<address>, 23)`.
- On connect it sends `E7 E7`, then `F1 0C`, `F1 06`, `F1 07`, `F1 16` (GET_FD), `F1 01`, `F1 09`.
  After the `F1 0C` answer it also asks `F1 0D`.
- With validation on (default) it drops the connection after 5 s unless `F1 09` is answered.
- Frames whose bus number is not below the number of buses from `F1 0C` are dropped
  ("GVRET frame on invalid bus").
- `F1 16` answer: count of buses, then per bus flags[1] + data rate[4]; a count of 0 = no FD.
- Frames from SavvyCAN: `F1 00 id[4] bus[1] len[1] data[len] 00` — bus is masked with `& 3`,
  so SavvyCAN can only address buses 0..3 when transmitting.
- SavvyCAN also has socketcand (Kayak) and Lawicel clients — candidates for later.

## Session start

The host first sends `E7 E7` = "switch to binary mode". Every command after that
starts with `F1`, followed by a command byte.

## Commands host → device (`F1 <cmd> ...`)

| cmd | Name | Host sends | Device answers |
|---|---|---|---|
| 0x00 | build CAN frame (transmit) | `F1 00 id[4] bus[1] len[1] data[len] 00` — id bit31 = extended | — (frame goes onto bus `bus`) |
| 0x01 | time sync | `F1 01` | `F1 01 time_us[4]` |
| 0x02 | digital inputs | `F1 02` | `F1 02 bits[1] checksum[1]` |
| 0x03 | analog inputs | `F1 03` | `F1 03 7×uint16 checksum[1]` |
| 0x04 | set digital outputs | `F1 04 bits[1]` | — |
| 0x05 | setup CAN bus | `F1 05 bus0[4] bus1[4]` — speed in bits 19..0, bit31 = "flags valid", bit30 = enabled, bit29 = listen-only | — |
| 0x06 | get CAN bus params | `F1 06` | `F1 06 flags0[1] speed0[4] flags1[1] speed1[4]` — flags: bit0 enabled, bit4 listen-only |
| 0x07 | device info | `F1 07` | `F1 07 build[2] eeprom_ver[1] file_type[1] auto_log[1] single_wire[1]` |
| 0x09 | keepalive | `F1 09` | `F1 09 DE AD` |
| 0x0C | number of buses | `F1 0C` | `F1 0C count[1]` |
| 0x0D | get extended buses | `F1 0D` | `F1 0D` + 15 bytes (zeros if none) |
| 0x0E | set extended buses | `F1 0E` + params | — |

## Received frame device → host (the stream)

```
F1 00  time_us[4]  id[4]  len_bus[1]  data[len]  checksum[1]
         │           │       │                     └ XOR checksum; SavvyCAN does not check it
         │           │       └ low nibble = data length 0..8, high nibble = bus number
         │           └ bit31 = extended (29-bit) ID
         └ microseconds since the time base (32-bit, wraps)
```
WiCAN has a single bus and leaves the high nibble at 0. Note: its checksum is
computed over the wrong buffer, which shows the host ignores it.

## Mapping to MULTI CANBRIDGE

- Bus number = source of the mirrored frame: MCU1-A = 0, MCU1-B = 1, MCU2-A = 2,
  MCU2-B = 3, MCU3-A = 4, MCU3-B = 5 (the ESP32 knows the source from the
  mirror state in the node replies).
- `F1 0C` (number of buses) → 7: buses 0..5 = external channels, 6 = the internal bus
  itself (commands, replies, frames of unknown origin).
- `F1 05` / `F1 06` (bus speed) → later, when the external channel speed becomes
  a node command; until then report 500000 for every bus.
- `F1 00` from the host (transmit) → later: injection into an external channel
  through a node (needs a new node command).
- Bandwidth: worst case ~4000 frames/s × ~20 bytes ≈ 80 KB/s, fine for Wi-Fi.
