# app_cannectivity_lin: CANnectivity + LIN

**English** | [Українська](README.uk.md)

<img src="doc/img/two_adapters_test.webp" alt="Two USBCANFD LIN adapters used for the tests" width="350">

Firmware for the **USBCANFD LIN** adapter: one CAN FD channel and one LIN channel
on an STM32G431CB, built on [Zephyr](https://zephyrproject.org) and
[CANnectivity](https://github.com/CANnectivity/cannectivity).
The same firmware also builds for the **CANBRIDGE G473** board (three CAN FD channels and
one LIN channel, see [CANBRIDGE G473](#canbridge-g473)).

- **CAN FD** works as a standard gs_usb device: Linux SocketCAN (`can0`), candle_api,
  CANgaroo and any other gs_usb tool.
- **LIN** is a second USB interface with the lin_usb protocol of
  [CANgaroo](https://github.com/Schildkroet/CANgaroo) (LindeApiDriver): commander
  (master) with schedule tables, responder (slave), bus monitor, sleep and wakeup.
- The LIN controller is a Zephyr LIN API driver for the STM32 USART
  (`st,stm32-lin`), proposed for upstream Zephyr (see [Upstream](#upstream)).

```
Composite USB device, VID:PID 1d50:606f
 ├─ IF0  gs_usb   (vendor, protocol 0xFF)  CAN FD   -> Linux gs_usb / candle_api
 ├─ IF1  lin_usb  (vendor, protocol 0x01)  LIN      -> CANgaroo LindeApiDriver
 └─      DFU runtime (from CANnectivity)
```

## Hardware

| Function | Pin |
| --- | --- |
| CAN RX / BOOT0, CAN TX | PB8, PB9 |
| CAN termination (120 Ohm) | PB5 |
| LIN TX, LIN RX (USART1, TJA1021) | PB6, PB7 |
| LIN commander pull-up (1 kOhm) | PB4 |
| LEDs CAN RX / TX, LIN RX / TX | PA6, PA5, PA3, PA4 |
| USB | PA11, PA12 |

The LIN transceiver is always in normal mode, its VBAT (12 V) comes from the LIN connector.
Without 12 V the LIN frames are reported with errors.

### CANBRIDGE G473

Board [`canbridge_g473`](https://docs.zephyrproject.org/latest/boards/canmodule/canbridge_g473/doc/index.html)
(STM32G473CB) is already in Zephyr; LIN is added by the application overlay
`app/boards/canbridge_g473_stm32g473xx.overlay`.

| Function | Pin |
| --- | --- |
| CAN1, CAN2, CAN3 | gs_usb channels 0, 1, 2 (`canX`, `canX+1`, `canX+2`) |
| LIN TX, LIN RX (USART3, TJA1021) | PB10, PB11 |
| TJA1021 SLP_N | PB2 |
| STATUS LED (LIN activity, RX and TX) | PA5 |

- SLP_N is driven by the `lin-transceiver-gpio` driver: low after power-up, high after
  *Start* in CANgaroo, low again after *Stop*.
- The LIN commander pull-up (INH -> diode -> 1 kOhm, C = 1 nF) is a soldering option. Without
  it the board works as a responder or a bus monitor.
- The LIN transceiver is not fitted on every board; without it LIN frames are reported with
  errors, CAN is not affected.

Tested with three LIN adapters: CANBRIDGE G473 as a bus monitor (frame lengths 1 to 8) and as
a responder, with two USBCANFD LIN adapters as commander and responder.

## Building

Requirements: [Zephyr SDK](https://docs.zephyrproject.org/latest/develop/toolchains/zephyr_sdk.html)
1.0.1 or later, Python 3.12 or later, `west`
(see the Zephyr [Getting Started Guide](https://docs.zephyrproject.org/latest/develop/getting_started/index.html)).

### New workspace

The project lives in the [Zephyr_projects](https://github.com/AlekseyMamontov/Zephyr_projects)
repository and is used as an extra Zephyr module. Its `west.yml` creates a workspace from the
author's forks:

- Zephyr: [AlekseyMamontov/Zephyr](https://github.com/AlekseyMamontov/Zephyr), branch `main`;
- CANnectivity: [AlekseyMamontov/cannectivity](https://github.com/AlekseyMamontov/cannectivity),
  branch `gs-usb-tx-queue` (fix for a gs_usb TX lockup, CANnectivity issue #217, not merged
  upstream yet).

```bash
west init -m https://github.com/AlekseyMamontov/Zephyr_projects \
  --mf app_cannectivity_lin/west.yml lin-ws
cd lin-ws
west update
west build -p -b usbcanfd_lin Zephyr_projects/app_cannectivity_lin/app -- \
  -DZEPHYR_EXTRA_MODULES=$PWD/Zephyr_projects/app_cannectivity_lin
```

For the CANBRIDGE G473 board use `-b canbridge_g473`:

```bash
west build -p -b canbridge_g473 Zephyr_projects/app_cannectivity_lin/app -- \
  -DZEPHYR_EXTRA_MODULES=$PWD/Zephyr_projects/app_cannectivity_lin
```

### Existing Zephyr workspace

If your workspace already has Zephyr and the CANnectivity module (`west list cannectivity`),
clone `Zephyr_projects` into it and build the same way:

```bash
west build -p -b usbcanfd_lin Zephyr_projects/app_cannectivity_lin/app -- \
  -DZEPHYR_EXTRA_MODULES=$PWD/Zephyr_projects/app_cannectivity_lin
```

Tested with Zephyr `1b3f4f14ad20` (4.5.99) and Zephyr SDK 1.0.1.

Build without `--sysbuild`: the `app/sysbuild*` files are for MCUboot and are not used yet.

This CMake warning is expected and harmless:
`No SOURCES given to Zephyr library: drivers__lin` (the LIN driver is built in this module).

## Flashing

- **ST-LINK:** `west flash` (OpenOCD).
- **USB DFU:** enter the ROM bootloader through the `nSWBOOT0` option bit, as described for the
  [USBCANFD SOLO](https://docs.zephyrproject.org/latest/boards/canmodule/usbcanfd_solo/doc/index.html),
  then flash with `dfu-util`.

## Host side

### Linux

CAN FD: the kernel `gs_usb` driver binds automatically, the channel appears as `canX`:

```bash
sudo ip link set can0 up type can bitrate 500000 dbitrate 2000000 fd on
```

LIN: CANgaroo talks to the LIN interface through libusb. Install the udev rule so that
no root is needed:

```bash
sudo cp 99-usbcanfd-lin.rules /etc/udev/rules.d/
sudo udevadm control --reload && sudo udevadm trigger
```

### CANgaroo

Build [CANgaroo](https://github.com/Schildkroet/CANgaroo) from source (a version with the
LindeApiDriver). The adapter shows up as `LindeX_CH0`.

- **Setup Interface:** LIN mode Master (with an LDF), Slave or Listen only.
- **Window → LIN Control:** Sleep and Wakeup buttons for each LIN channel.
  In Listen only mode the adapter never answers headers or sends frames; the
  only exception is the Wakeup button, which sends a wakeup pulse to wake a
  sleeping bus.
- **Generator View:** *Add Manual* with the LIN ID (hex) and DLC, then *Send*, changes the
  data of a publisher frame while the schedule runs.

Test LDF files for two adapters in `doc/`:

- `test_two_adapters.ldf`: basic test, Master + Slave or Master + Listen only.
- `test_master_empty_slot.ldf`: Master + Slave, slots without a response must not delay
  the next frame.
- `test_monitor_lengths.ldf`: Master + Listen only, responses of 1 to 8 bytes.

### Windows

The device announces WinUSB through MS OS 2.0 descriptors, so no driver installation
should be needed. Not tested yet.

### Terminal tools: lin-utils

[`tools/lin-utils`](tools/lin-utils) works with the LIN bus in a terminal without
CANgaroo, in the spirit of can-utils. It uses libusb and the same lin_usb protocol.

| Tool | What it does |
| --- | --- |
| `lindump` | print the bus like `candump` (monitor, never transmits); `-T`: table, one line per LIN ID, changed bytes in green |
| `linsend` | send frames like `cansend`: `11#0102AABB` as master, `30#R8` to read a slave, `-s` to answer as slave |
| `linctl` | adapter information, go-to-sleep, wakeup |
| `lininfo` | show what an LDF file describes; `linsend -f`/`lindump -f` use the same LDF |

```bash
cd tools/lin-utils
cmake -B build && cmake --build build
./build/lindump -T             # table mode
./build/linsend 11#0102AABB    # send one frame as master
./build/linctl info            # adapter information
```

## Project layout

| Path | Contents |
| --- | --- |
| `zephyr/module.yml`, `Kconfig`, `CMakeLists.txt` | Zephyr module (board root, DTS root) |
| `boards/canmodule/usbcanfd_lin/` | Board definition (USBCANFD LIN) |
| `drivers/lin/st/` | STM32 USART LIN driver (Zephyr LIN API) |
| `dts/bindings/` | `st,stm32-lin` and `lin_usb` bindings |
| `subsys/usb/device_next/class/lin_usb.c` | lin_usb USB class |
| `include/lin_usb/` | lin_usb protocol and class API |
| `app/` | CANnectivity application + LIN engine (`app/src/lin.c`) |
| `app/boards/` | Per-board overlays: `usbcanfd_lin`, `canbridge_g473` |
| `tools/lin-utils/` | Terminal tools for the host: lindump, linsend, linctl, lininfo (libusb) |
| `doc/*.ldf`, `doc/LDF.md` | Test LDF files for two adapters and a description of the LDF structure |
| `doc/img/` | Board photos |

## Upstream

The board and the LIN driver are proposed for Zephyr:
[#128425](https://github.com/zephyrproject-rtos/zephyr/pull/128425) (board `usbcanfd_lin`) and
[#128426](https://github.com/zephyrproject-rtos/zephyr/pull/128426) (STM32 USART LIN driver,
`st,stm32-lin`). Once they are merged, the copies in this module will be removed, including
the temporary `lin3` node in the CANBRIDGE G473 overlay.

Protocol reference for lin_usb: the CANgaroo firmware
[STM32G4_TinyUSB_CanLinAio](https://github.com/Schildkroet/CANgaroo/tree/master/firmware/STM32G4_TinyUSB_CanLinAio)
and [docs/usb_interfaces.md](https://github.com/Schildkroet/CANgaroo/blob/master/docs/usb_interfaces.md).

## Acknowledgements

Many thanks to [Schildkroet](https://github.com/Schildkroet) for keeping
[CANgaroo](https://github.com/Schildkroet/CANgaroo) alive and moving it forward: the
LindeApiDriver, the lin_usb protocol and its reference firmware made the LIN side of this
project possible.

## License

Apache-2.0 (`LICENSE`), except:

- `include/lin_usb/lin_usb_protocol.h`: MIT, Copyright (c) 2026 Schildkroet, copied unmodified
  from the CANgaroo firmware (`LICENSES/MIT.txt`). `lin_usb.c` is a port of the MIT licensed
  `lin_usb.c` of the same firmware.
- `app/` is based on the CANnectivity application, Apache-2.0,
  Copyright (c) 2024-2026 Henrik Brix Andersen.
