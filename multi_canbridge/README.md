# MULTI CANBRIDGE — three-channel CAN bridge with Wi-Fi

*[Українська версія](README.uk.md)*

MULTI CANBRIDGE (`multi_canbridge`) is a board with **three independent CAN bridges** and a **Wi-Fi
control node**. Each bridge sits in the break of a vehicle CAN bus and forwards traffic
between its two sides with zero frame loss. Later it can also filter and substitute frames
from tables that you load at runtime. The ESP32-S3 controls the bridges, shows their traffic
in a web page and streams it to PC tools over Wi-Fi.

The firmware is built on [Zephyr RTOS](https://zephyrproject.org/). The bridge hot path runs
directly on the STM32 FDCAN registers.

<img width="800" alt="image" src="https://github.com/user-attachments/assets/5503d248-2554-428d-b192-51fbdbaa5c6b" />


> **Status: work in progress.** The internal bus, the commands and the web page are verified
> on hardware. Bridge forwarding under load, GVRET and USB/IP build and pass host-side
> tests, and the bench tests are running now. See [STATUS.md](STATUS.md).

## Features

- **3 × CAN bridge** (STM32G473, classic CAN, 500 kbit/s). Each bridge has two external channels, A and B.
  - The register-level forwarding path takes a frame from RX FIFO and writes it straight into the TX FIFO of the other channel. It applies back-pressure instead of dropping frames.
  - 11-bit and 29-bit IDs, RTR frames and DLC 0 pass through unchanged.
  - The bridges are on at power-up. Each direction (A→B, B→A) can be switched off by command.
  - The bridge recovers from bus-off by itself.
  - The substitution engine uses a double buffer and an atomic pointer swap. An empty table means a transparent bridge.
- **Internal control bus** (classic CAN, 1 Mbit/s) between the ESP32 and the three STM32s:
  - commands and replies have the highest priority on the bus;
  - the nodes stay silent unless they are asked;
  - one channel at a time can be **mirrored** to the bus 1:1, so 11-bit and 29-bit frames are lossless.
- **ESP32-S3 Wi-Fi node:**
  - web page in English and Ukrainian: bridge on/off, direction, mirror, node state and a frame log;
  - **GVRET** server (TCP 23) for [SavvyCAN](https://github.com/collin80/SavvyCAN);
  - **USB/IP gs_usb** server (TCP 3240). Linux sees the board as a candleLight/gs_usb adapter, and the in-kernel `gs_usb` driver creates `can0` over Wi-Fi.

## Hardware

| Part | Role | CAN |
|---|---|---|
| MCU1 — STM32G473 | bridge 1 | internal: FDCAN1 (PB8/PB9) · A: FDCAN2 (PB12/PB13) · B: FDCAN3 (PA8/PA15) |
| MCU2 — STM32G473 | bridge 2 | internal: FDCAN2 (PB5/PB6) · external: FDCAN1 + FDCAN3 |
| MCU3 — STM32G473 | bridge 3 | internal: FDCAN2 (PB5/PB6) · external: FDCAN1 + FDCAN3 · SPI link to the ESP32 |
| ESP32-S3-N8R2 | control, Wi-Fi | internal bus over TWAI (RX io47 / TX io48) |

Other details:
- Each STM32 has a 16 MHz crystal, giving a 160 MHz core clock and an 80 MHz FDCAN clock.
- Each external channel has its own transceiver and a 120 Ω jumper (`CANx_120`).
- The internal bus is terminated on the board at both ends and is also brought out to the *Internal CAN_H / CAN_L* header.

## How it works

```
 vehicle bus A ──┐                    ┌── vehicle bus B
                 │   MCU1 (bridge)    │
                 └── FDCAN2 ⇄ FDCAN3 ─┘        (MCU2, MCU3: the same)
                          │ FDCAN1
 ═════════════ internal CAN bus, 1 Mbit/s ═════════════
                          │ TWAI
                      ESP32-S3 ── Wi-Fi ──  web page · SavvyCAN (GVRET) · Linux can0 (USB/IP)
```

### Internal bus protocol

The full description is in [`common/include/multi_canbridge_protocol.h`](common/include/multi_canbridge_protocol.h).
Only five identifiers are reserved. Everything else on the internal bus is mirror traffic.

| ID | From | Meaning |
|---|---|---|
| standard `0x000` | ESP32 | command: `[opcode][node mask][arguments]` |
| extended `0x00000000` | — | kept free, so mirror frames can never overtake replies |
| extended `0x00000001..3` | MCU1..3 | reply: `[opcode][result][flags][fw][forwarded A][forwarded B]` |
| any other | mirroring node | external frame copied 1:1 |

Standard `0x000` wins arbitration against every other frame. The extended replies have base
ID 0, so they win against every other standard and extended ID. Because of this, the mirror
never delays a command or a reply.

If an external frame happens to use one of the reserved IDs, the node encodes it on its own
reply ID with markers `E0`/`E8`.

## Repository layout

```
multi_canbridge/
├── boards/canmodule/multi_canbridge/  Zephyr board definition (3 × STM32G473 + ESP32-S3)
├── common/include/multi_canbridge_protocol.h  internal bus protocol, shared by both sides
├── stm32/                              bridge firmware (one source, three board variants)
├── esp32_web/                          ESP32-S3: Wi-Fi AP, web page, GVRET, USB/IP gs_usb
├── tools/bridge_test.sh                automatic bridge test from a Linux PC (can-utils)
├── docs/                               GVRET notes, test sequence (PDF), board photo
├── CONCEPT.md                          design decisions and roadmap (Russian)
└── STATUS.md                           current state and test plan (Russian)
```

## Building

You need Zephyr 4.5 or newer and the Zephyr SDK. You do not have to copy the board into the
Zephyr tree: each application adds `boards/` to `BOARD_ROOT` in its `CMakeLists.txt`.

From the root of your west workspace:

```bash
# three bridge nodes (the node number comes from the board variant)
west build -p -b multi_canbridge/stm32g473xx/mcu1 multi_canbridge/stm32 -d build/mcu1
west build -p -b multi_canbridge/stm32g473xx/mcu2 multi_canbridge/stm32 -d build/mcu2
west build -p -b multi_canbridge/stm32g473xx/mcu3 multi_canbridge/stm32 -d build/mcu3

# ESP32-S3
west build -p -b multi_canbridge/esp32s3/procpu multi_canbridge/esp32_web -d build/esp32_web
```

Flashing:
- **STM32:** `west flash -d build/mcu1` (ST-Link), or write `build/mcuN/zephyr/zephyr.bin` at `0x08000000` with STM32CubeProgrammer.
- **ESP32-S3:** `west flash -d build/esp32_web --esp-device /dev/ttyACM0`.

## Quick start

1. Power the board and connect to the Wi-Fi network **`MULTI_CANBRIDGE`** (password `multicanbridge`).
2. Open **http://192.168.4.1/**. Use *Ping all* to see all three nodes.
3. Connect PC tools:
   - **SavvyCAN:** *Connection → Add new device → Network (GVRET)* → `192.168.4.1`, then press the **GVRET** button on the web page. Bus numbers 0–5 are MCU1-A … MCU3-B, and bus 6 is the internal bus.
   - **Linux SocketCAN** over USB/IP. This gives one listen-only channel that carries the mirrored traffic:
     ```bash
     sudo modprobe vhci-hcd
     sudo usbip attach -r 192.168.4.1 -b 1-1
     sudo ip link set can0 type can bitrate 500000 listen-only on
     sudo ip link set can0 up && candump can0
     ```
4. Choose what to watch with the **Mirror A / Mirror B** buttons of a node.

## Testing

Connect two adapter channels to channels A and B of one bridge and run:

```bash
./tools/bridge_test.sh -a can2 -b can3                        # single frames + 20000-frame flood
./tools/bridge_test.sh -a can2 -b can3 -i can1 --interactive  # + bridge on/off and mirror
```

The full bench sequence is in [docs/MULTI_CANBRIDGE_TESTS.pdf](docs/MULTI_CANBRIDGE_TESTS.pdf).

## Roadmap

- Runtime filter/substitution tables: monopoly upload over the internal bus with CRC and a timeout, and storage in flash.
- Node commands for the external channel bitrate and for frame injection. With them, the board will be able to send frames from SavvyCAN and from `cansend can0`.
- Multi-channel gs_usb (`can0`…`can6`), CANBlaster for CANgaroo, and RealDash for dashboards.
- The real ESP32-S3 USB as a gs_usb device, for Android and RealDash.

## Related projects

- [CANnectivity](https://github.com/CANnectivity/cannectivity): open-source gs_usb firmware for Zephyr.
- [USBCANFD_for_CANnectivity](https://github.com/AlekseyMamontov/USBCANFD_for_CANnectivity): CAN FD / LIN adapters by the same author.
- Board definitions in Zephyr: [boards/canmodule](https://github.com/zephyrproject-rtos/zephyr/tree/main/boards/canmodule).
- [can-module.com](http://can-module.com/)

## License

[Apache License 2.0](LICENSE). Every source file carries `SPDX-License-Identifier: Apache-2.0`.

## Author

Oleksii Mamontov — [github.com/AlekseyMamontov](https://github.com/AlekseyMamontov)
