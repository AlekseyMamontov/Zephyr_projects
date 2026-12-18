# lindump

Print the frames of a LIN bus in a terminal, in the spirit of `candump` from can-utils.

`lindump` talks to a LIN adapter with the lin_usb protocol (the one used by the
CANgaroo LindeApiDriver) through libusb. The channel is put into monitor mode:
the adapter never transmits, every frame on the bus is shown.

## Build

```bash
sudo apt install build-essential pkg-config libusb-1.0-0-dev
cmake -B build && cmake --build build
```

Access to the adapter without root needs the udev rule from the project root
(`99-usbcanfd-lin.rules`).

## Usage

```bash
./build/lindump -l            # list the connected LIN adapters
./build/lindump               # adapter 0, channel 0, 19200 bit/s
./build/lindump -a 1 -t d     # second adapter, time since the previous frame
./build/lindump -e            # only frames with errors
./build/lindump -T            # table: one line per LIN ID, changed bytes in green
```

| Option | Meaning |
| --- | --- |
| `-l` | list the LIN adapters and exit |
| `-a INDEX` | adapter index from `-l` (default 0) |
| `-c CHANNEL` | LIN channel of the adapter (default 0) |
| `-b BITRATE` | bus bitrate, 1000..20000 bit/s (default 19200) |
| `-t z\|d\|a\|n` | timestamp: since the first frame, delta, host time, none |
| `-x` | also show the protected identifier (PID) |
| `-e` | show only frames with errors |
| `-n COUNT` | exit after COUNT frames |
| `-T` | table mode: one line per LIN ID, redrawn in place, changed bytes green for 1 s |

The adapter can be used by one program at a time: close CANgaroo first.

The tool is built on the host, separately from the Zephyr firmware.

## Output

```
(0000.000)  lin0  RX  11  [1]  00                       enhanced
(0000.012)  lin0  RX  12  [2]  EA 6C                    enhanced
(0000.090)  lin0  RX  30  [0]  ERROR: no response
(0000.100)  lin0  RX  3C  [8]  00 FF FF FF FF FF FF FF  classic  SLEEP
(0004.100)  lin0  RX  --  WAKEUP
```

Each line: time, channel, direction, LIN ID, response length, data, checksum type
or error, and SLEEP for a go-to-sleep command.

## Table mode (-T)

```
lindump  lin0  19200 bit/s  frames 19  errors 2  wakeups 0  bus awake

  ID  PID  LEN  DATA                      CHECKSUM  PERIOD     COUNT  ERRORS  STATE
  11   11  [1]  00                       enhanced    90 ms         2       0  ok
  18   D8  [8]  FE 8A EA BB ED 95 A8 36  enhanced    90 ms         2       0  ok
  30   F0  [0]                           -           90 ms         2       2  no response
```

Changed bytes are shown in green for one second, errors in red, a go-to-sleep
command in yellow. The screen does not scroll, like `cansniffer` from can-utils.

## Timestamps of short frames

In monitor mode the length of a response is not known in advance. A response of
8 bytes ends at its last byte, a shorter one when the next header (break) starts.
So the timestamp of a frame with 1 to 7 bytes is the time of the next break, and
an 8-byte frame looks a few milliseconds "early" next to them.

