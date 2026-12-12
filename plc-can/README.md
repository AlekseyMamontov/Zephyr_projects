# PLC CAN module 220V — Zephyr firmware  | can-module.com

**English** | [Українська](README_uk.md) 

CAN I/O module for the machine controlled by the CAN TFT panel (`app_panel`): 6 dry-contact inputs, a mains (220 V)
detector, 8 triac outputs and 2 K-type thermocouples. This is the Zephyr port of the CMSIS firmware
`PLC_CAN_module_220V`. The CAN frames stay the same, so the panel works with it unchanged.



<img width="800" alt="image" src="https://github.com/user-attachments/assets/748681c3-7f89-4100-b29a-9a78110c0aef" />


## Hardware

| Part | Pins | Notes |
|---|---|---|
| MCU | STM32F072CB, HSE 8 MHz → PLL 48 MHz |
| CAN | PB8 RX / PB9 TX, ISO1050 | 500 kbit/s |
| Inputs 1..6 | PA8, PA9, PA10, PA11, PA12, PA15 | PC817C, dry contact to GND, closed = low level |
| Mains detector | PB2 | PC814A, low level while 220 V is present |
| Outputs 0..7 | PA0..PA7 | ULN2803 → MOC3063 (some boards MOC3051) → BTA204, high level = on |
| Thermocouples | SPI2: SCK PB13, MISO PB14; CS PB11 (temperature 1), PB12 (temperature 2) | 2 × MAX6675 behind ADuM isolators, 750 kHz |
| Node address | 74HC165: data PB4, clock PB3, load PC13 | DIP switch SW1, bits 0..6 |
| LEDs | STATUS PB0, ERROR PB1 | on at low level |

The board definition is `boards/canmodule/plc_can_module/` and is found automatically.

## Build

### Requirements

- Zephyr (tested with `main`, 4.5.99) in a west workspace
- Zephyr SDK (tested with 1.0.1, `arm-zephyr-eabi` toolchain)
- Python virtual environment with west and the Zephyr requirements

The setup is the standard one from the Zephyr
[Getting Started Guide](https://docs.zephyrproject.org/latest/develop/getting_started/index.html).
Only the `hal_stm32`, `cmsis` and `cmsis_6` modules are needed.

### Get the sources

Put this folder into the workspace next to `zephyr/`:

```
my-workspace/
├── zephyr/
├── modules/
└── plc-can/        <- this project
```

Copy the `plc-can` folder from this repository there, or clone the repository and copy the folder:

```
cd my-workspace
git clone https://github.com/AlekseyMamontov/Zephyr_projects.git
cp -r Zephyr_projects/plc-can .
```

### Build

```
cd my-workspace
source .venv/bin/activate          # or wherever the Python environment of west is
west build -b plc_can_module plc-can -d build/plc-can -p always
```

- `-b plc_can_module` — the board; its definition is in `boards/canmodule/plc_can_module/` of this project
  and is found automatically (`BOARD_ROOT` in `CMakeLists.txt`), nothing has to be copied into Zephyr.
- `-d build/plc-can` — the build folder.
- `-p always` — clean build; drop it for an incremental build.

The result is `build/plc-can/zephyr/zephyr.hex` (and `zephyr.bin`, `zephyr.elf`).

Expected size: Flash 24.8 KB (20 %), RAM 6.9 KB (42 %); the build has no warnings.

### Flash

```
west flash -d build/plc-can                     # J-Link (default runner)
west flash -d build/plc-can -r openocd          # ST-Link through OpenOCD
```

Any other programmer (STM32CubeProgrammer, ST-Link utility) can write `zephyr.hex` directly.

### Change options

```
west build -d build/plc-can -t menuconfig       # interactive, menu "PLC CAN module"
```

or add lines to `prj.conf`, for example:

```
CONFIG_PLC_NODE_ADDRESS_DEFAULT=4
CONFIG_PLC_MASTER_TIMEOUT_MS=5000
```

All options are listed in [Options](#options-kconfig).

## CAN protocol

Node address N comes from the DIP switch (0 on the switch → `CONFIG_PLC_NODE_ADDRESS_DEFAULT`, 3).
The panel expects N = 3.

| Identifier | Direction | Data |
|---|---|---|
| 0x000 | in | NMT, CiA 301: byte 0 command (01 start, 02 stop, 80 pre-operational, 81 reset node, 82 reset communication), byte 1 node (0 = all) |
| 0x180 + N | out | inputs, 1 byte: bits 0..4 inputs 1..5, bit 6 mains (0 = 220 V present), bit 7 input 6; bit = pin level, 1 = contact open |
| 0x200 + N | in | outputs: byte 0 values, byte 1 mask (a 1-byte frame changes all 8); mask 0 asks for the state |
| 0x280 + N | out | temperatures: bytes 0..1 temperature 1, bytes 2..3 temperature 2, °C, little endian; 0xFFFF = thermocouple open |
| 0x380 + N | out | reply to mask 0: byte 0 outputs, byte 1 inputs |
| 0x700 + N | out | heartbeat: 0x00 boot-up once, then the NMT state (05 operational, 04 stopped, 7F pre-operational) |

When frames are sent:

- **Inputs** — at once on every change and again every 200 ms. A lost frame is repaired by the next one.
- **Temperatures** — every 500 ms (the MAX6675 needs up to 220 ms per conversion).
- **Heartbeat** — every second.
- A frame is never dropped because the controller is busy: it stays pending and is sent again on the next pass of the loop.
- Only one frame of each kind is in a transmit mailbox at a time. The driver sends frames with the same identifier
  in mailbox order, not in request order, so otherwise a newer input state could be overtaken by an older one.

Inputs and temperatures are sent and output commands are accepted only in the NMT operational state.
The module starts operational because the panel never sends NMT start (`CONFIG_PLC_START_OPERATIONAL`).

## Safe state

- NMT stop switches all outputs off.
- Master watch: the panel (node 1) sends a heartbeat every second. The watch starts with its first heartbeat; after
  that the outputs go off when it is missing for `CONFIG_PLC_MASTER_TIMEOUT_MS` (3 s). A panel with older firmware
  (no heartbeat) never starts the watch and keeps working as before.
- The panel re-sends the wanted state of its outputs every second, so after a PLC reset or a master-lost period the
  outputs come back within a second.
- After a reset (watchdog 2 s, power) all outputs start off.
- Bus-off does not switch the outputs off: a short bus-off recovers in milliseconds, and the master watch covers a
  long one.

## LEDs

- STATUS: blinks 1 Hz — operational, 4 Hz — pre-operational, on — stopped.
- ERROR: on — CAN error-passive / bus-off or master lost; blinks — a thermocouple is open.

## Options (`Kconfig`)

| Option | Default | |
|---|---|---|
| `PLC_NODE_ADDRESS_DEFAULT` | 3 | address when the switch reads 0 |
| `PLC_CAN_BITRATE` | 500000 | fixed, bit 7 of the switch is ignored as before |
| `PLC_START_OPERATIONAL` | y | start without NMT start |
| `PLC_INPUTS_PERIOD_MS` | 200 | repeat period of the input frame |
| `PLC_TEMPERATURE_PERIOD_MS` | 500 | read and send period of the temperatures |
| `PLC_HEARTBEAT_PERIOD_MS` | 1000 | |
| `PLC_MASTER_NODE_ADDRESS` | 1 | master (panel) heartbeat to watch, 0 = off |
| `PLC_MASTER_TIMEOUT_MS` | 3000 | |

## Layout

| File | |
|---|---|
| `src/main.c` | start-up order, main loop, watchdog, safe state |
| `src/can_node.c` | controller, filters, NMT, heartbeat, sending with retry |
| `src/inputs.c` | gpio-keys events → input byte, send on change and periodically |
| `src/outputs.c` | output command, safe state, state reply |
| `src/thermocouples.c` | MAX6675 through the Zephyr sensor driver |
| `src/node_address.c` | 74HC165 / DIP switch |
| `src/status_leds.c` | STATUS and ERROR LEDs |
| `boards/canmodule/plc_can_module/` | board definition (devicetree, defconfig) |
| `doc/PLAN_ru.md` | port plan and notes (Russian) |

## Differences from the CMSIS firmware

Fixed:

- input debounce array overflow: `pin_reg_shift[6]` was indexed up to 7, so `input_mask` followed input 6 (PA15);
  with PA15 low all inputs froze (now the Zephyr gpio-keys driver, 20 ms debounce, 100 ms for the mains detector)
- an input change was lost when all transmit mailboxes were busy (no retry)
- inputs and temperatures were sent only on change (no recovery from a lost frame)
- automatic bus-off recovery was off
- `CAN_transmit` was called from an interrupt and from the main loop without a lock
- the NMT command and node bytes were swapped against CiA 301
- the mains detector was not reported
- heartbeat only at start-up; no watchdog

Changed:

- the state reply (mask 0) goes to 0x380 + N; the CMSIS firmware sent it to 0x280 + N by mistake, the same identifier as the temperatures
- an open thermocouple is sent as 0xFFFF (the panel shows it as a fault, as before)

## Status

Builds without warnings. Works on the machine together with the CAN TFT panel.

Planned:

- settings stored in flash (NVS) and changed over CAN (SDO)
- triac phase control (boards with MOC3051) and burst mode, synchronised to the mains zero crossing

## License

Apache-2.0 (see the SPDX headers of the files).
