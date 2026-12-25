# lin-utils

**English** | [Українська](README.uk.md)

Terminal tools for a LIN adapter with the lin_usb protocol (the one used by the
CANgaroo LindeApiDriver), in the spirit of can-utils:

| Tool | Like | What it does |
| --- | --- | --- |
| `lindump` | `candump`, `cansniffer` | print the frames on the bus (monitor, never transmits) |
| `linsend` | `cansend` | send frames as master, read a slave response, or answer as slave |
| `linscan` | — | find the frame identifiers an unknown device answers |
| `linctl` | `ip link` | adapter information, go-to-sleep, wakeup, stop |
| `lininfo` | — | show what an LDF file describes (no adapter needed) |

The tools use libusb; the shared protocol code is in `lin_usb_host.c`, the LDF
reader in `ldf_parser.c`.

## Build

```bash
sudo apt install build-essential cmake pkg-config libusb-1.0-0-dev
cmake -B build && cmake --build build
```

An LDF that breaks a rule of the specification but can still be used (for
example a signal subscriber that is not listed in `Nodes`, LIN 2.2A 9.2.3.1)
loads with a warning. Also checked: identifiers outside 0..59 or used twice,
an unknown publisher, a signal that does not fit in its frame or belongs to
another publisher. To reject such
files instead, build with `cmake -B build -DLDF_STRICT=ON`.

Install, so the tools run from any folder without `./build/`:

```bash
cmake --install build --prefix ~/.local   # into ~/.local/bin, no sudo
# or for all users:
sudo cmake --install build                # into /usr/local/bin
```

Access to the adapter without root needs the udev rule from the project root
(`99-usbcanfd-lin.rules`). The tools are built on the host, separately from the
Zephyr firmware.

The adapter can be used by one program at a time (CANgaroo, lindump, linsend,
linscan or linctl). To watch what linsend does, run lindump or CANgaroo on a second adapter.

## lindump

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
| `-f FILE` | LDF file: frame names, length check, bitrate from `LIN_speed` unless `-b` is given |
| `-w FILE` | on exit write a draft LDF of what was seen on the bus |

### Output

```
(0000.000)  lin0  RX  11  [1]  00                       enhanced
(0000.012)  lin0  RX  12  [2]  EA 6C                    enhanced
(0000.090)  lin0  RX  30  [0]  ERROR: no response
(0000.100)  lin0  RX  3C  [8]  00 FF FF FF FF FF FF FF  classic  SLEEP
(0004.100)  lin0  RX  --  WAKEUP
```

Each line: time, channel, direction, LIN ID, response length, data, checksum type
or error, and SLEEP for a go-to-sleep command. Errors:

| Text | Meaning |
| --- | --- |
| `no response` | nobody answered the header |
| `checksum or length` | a wrong checksum, or fewer bytes than expected (the bytes received are shown) |
| `framing` | a damaged byte in the response, no data |

### Table mode (-T)

```
lindump  lin0  19200 bit/s  frames 19  errors 2  wakeups 0  bus awake

  ID  PID  LEN  DATA                      CHECKSUM  PERIOD     COUNT  ERRORS  STATE
  11   11  [1]  00                       enhanced    90 ms         2       0  ok
  18   D8  [8]  FE 8A EA BB ED 95 A8 36  enhanced    90 ms         2       0  ok
  30   F0  [0]                           -           90 ms         2       2  no response
```

Changed bytes are shown in green for one second, errors in red, a go-to-sleep
command in yellow. The screen does not scroll, like `cansniffer` from can-utils.

### Timestamps

The adapter stamps every frame with the time of its header, so the times and
the PERIOD column are exact to 1 ms, also for short responses that the
monitor can only end at the next break.


### With an LDF file (-f)

```bash
lindump -a 0 -T -f ../../doc/test_master_empty_slot.ldf
```

```
  ID  PID  NAME            LEN  DATA                      CHECKSUM  PERIOD     COUNT  ERRORS  STATE
  10   50  MasterCmd       [2]  11 22                    enhanced    50 ms        12       0  ok
  20   20  SlaveStatus     [3]  11 22 33                 enhanced    50 ms        12       0  length, LDF 2
  21   61  SlaveLong       [8]                           -            -            0       0  not seen
  30   F0  Missing         [0]                           -           50 ms        12      12  no response
```

The frames of the LDF are listed from the start ("not seen" until they come);
a frame that answers with another length than in the LDF is shown in yellow.
In the log mode the frame name is added at the end of the line, and
`LENGTH: LDF n` when the length differs.

### Draft LDF from the bus (-w)

```bash
lindump -a 0 -T -w capture.ldf     # listen for a few cycles, then Ctrl+C
lininfo capture.ldf                # check what was written
```

On exit lindump writes an LDF with what the monitor saw: the bitrate, the LIN
version (from the checksum type), one frame per identifier with its length and
last data (one 8-bit signal per byte), and a schedule table `Captured` with
the repeating order of the frames and the measured cycle.

What the monitor cannot know, and the comment at the top of the file lists:

- **who answers a frame**: every answered frame is published by `Master`;
  move the frames of a slave to a slave node before using `linsend -N`;
- **frames without an answer** are published by `Unknown`, length 8 is a guess;
- **signals**: one per byte; split them by hand if a byte holds several values;
- **slot delays** are measured from the header times and rounded to 10 ms
  (5 ms for fast tables); the order of the frames and the whole cycle are exact.

With the draft as it is, `linsend -f capture.ldf -S Captured` replays the whole
bus from one adapter: all answered frames are sent by it as master.

## linsend

Frames are written like in `cansend`, identifier and data in hex:

| Frame | Meaning |
| --- | --- |
| `11#0102AABB` | publish: header 0x11, then the data 01 02 AA BB |
| `11#01.02.AA.BB` | the same, dots between the bytes are allowed |
| `30#R8` | request: header 0x30, then read 8 bytes of slave response |
| `30#R` | request, response of unknown length (1..8 bytes, needs `frame-directions`) |
| `11#0102@20` | any frame + `@DELAY`: its slot lasts DELAY ms (5..65535) |

```bash
./build/linsend 11#0102AABB              # one frame as master
./build/linsend 30#R8                    # ask a slave for frame 0x30
./build/linsend 11#01 12#0203 30#R8      # three frames, one after another
./build/linsend -p 50 -n 10 11#01 12#02  # 10 cycles, a slot every 50 ms
./build/linsend 11#0102@10 12#AABBCC@20 30#R8@10   # own slot lengths, cycle 40 ms
./build/linsend 3C#7F06B200FF7FFFFF 3D#R8          # diagnostics: read the product ID of a slave
./build/linsend -s 30#1122334455667788   # slave: answer header 0x30 until Ctrl+C
```

| Option | Meaning |
| --- | --- |
| `-l` | list the LIN adapters and exit |
| `-a INDEX` | adapter index from `-l` (default 0) |
| `-c CHANNEL` | LIN channel of the adapter (default 0) |
| `-b BITRATE` | bus bitrate, 1000..20000 bit/s (default 19200) |
| `-L 1\|2` | LIN version: 2 = enhanced checksum (default), 1 = LIN 1.3 classic |
| `-p PERIOD` | repeat; slot length 5..65535 ms of the frames without `@DELAY` |
| `-n COUNT` | when repeating: number of schedule cycles (default: until Ctrl+C) |
| `-s` | responder (slave): answer the headers of the given frames |
| `-I` | strict node (with `-s` or `-N`): ignore the headers of other frames |
| `-T` | table mode as in lindump, with a `DIR` column: `TX` = sent by this adapter, `RX` = received |
| `-x` | also show the protected identifier (PID) |

Output, one line per frame as the adapter reports it:

```
lin0  TX  11  [4]  01 02 AA BB              enhanced
lin0  RX  30  [8]  11 22 33 44 55 66 77 88  enhanced
lin0  RX  31  [2]  ERROR: no response
```

The exit code is 0 when every frame was sent or answered, 1 otherwise, so
`linsend` can be used in scripts.

The lin_usb adapter schedules the bus itself and has no "send one frame"
request. `linsend` uploads the frames as a schedule table, starts it and stops it
after the expected frames. The identifiers 0x3C and 0x3D always use the
classic checksum. `3C#00FFFFFFFFFFFFFF` is the go-to-sleep command: use
`linctl sleep` for it.

A warning is printed when a slot is shorter than the longest frame the
specification allows (1.4 times the nominal length, LIN 2.2A 2.4.2).

Without `-p` and `@DELAY` the frames are sent once, one after another.
With `-p` or any `@DELAY` the table repeats; a frame without `@DELAY` then
gets the `-p` length (20 ms when `-p` is not given). The cycle is the sum of
the slot lengths.

### Schedule from an LDF file

```bash
linsend -a 1 -f ../../doc/test_two_adapters.ldf -S Normal   # master: run table Normal
linsend -a 0 -f ../../doc/test_two_adapters.ldf -N Slave1   # slave: answer as Slave1
lininfo ../../doc/test_two_adapters.ldf                      # see what the LDF contains
```

| Option | Meaning |
| --- | --- |
| `-f FILE` | LDF file; `LIN_speed` and `LIN_protocol_version` are used unless `-b` / `-L` are given |
| `-S TABLE` | master: one slot per entry of the schedule table, its `delay` is the slot length |
| `-N NODE` | slave: answer the frames published by this node, read the frames it subscribes to |
| `-I` | with `-N`: strict node, headers of other frames are ignored |

With `-S`, frames published by the master are sent with the initial values of
their signals (`Signals` section), frames published by a slave become requests
(`ID#Rlength`). `MasterReq` slots stay silent: the LDF holds no
request, and `3C 00 ..` would put the bus to sleep (needs `frame-directions`).
`SlaveResp` reads 8 bytes from 0x3D. Sporadic frames are silent too (no signal is updated).
A table with node configuration commands (`AssignNAD` and others) or event
triggered frames cannot be run; the other tables of the file can. A `delay`
with a part of a millisecond is rounded up.

With `-N` the frames of the node are answered
with the initial values of their signals, and the frames it subscribes to
(the node is listed as a subscriber of one of their signals) are read with
their LDF length.

By default a responder also reads and shows every other header on the bus
(handy for debugging). With `-I` it behaves as a LIN 2.x slave task: a frame
the node neither publishes nor subscribes to is ignored — not read and not
shown. The master request frame 0x3C is still read (go-to-sleep, node
configuration). `-I` and `ID#R` need firmware with the `frame-directions`
feature (`linctl info` lists it); an older firmware gives an error.

The frame name is printed at the end of each line. The adapter reports how many entries one of its tables takes
(32 on usbcanfd_lin, 64 on canbridge_g473). A longer `-S` table is an error. With `-N`, if there are not
enough slots, the frames the node publishes are kept and the frames to read are
dropped with a warning that lists their identifiers.

The LDF reader takes `Nodes`, `Signals`, `Frames`, `Schedule_tables` and the
names of `Sporadic_frames` and `Event_triggered_frames`; other sections are
skipped. A frame without a length (LIN 1.3, 2.0) gets it from its identifier:
2, 4 or 8 bytes. The big-endian signals of ISO 17987
(`LIN_sig_byte_order_big_endian`) are not supported: a warning is printed. In `Nodes`, `Commander` / `Responders` are accepted as well as
`Master` / `Slaves`. The structure of an LDF file and the test files are
described in [doc/LDF.md](../../doc/LDF.md).

### Whole bus test in one command

With four adapters on one LIN bus, the script opens a terminal window for every
node of [test_commander_3_responders.ldf](../../doc/test_commander_3_responders.ldf),
the commander last. A canbridge_g473, or a fifth adapter, becomes the monitor.

```bash
bash ../../doc/test_commander_3_responders.sh      # every responder shows all frames
bash ../../doc/test_commander_3_responders.sh -I   # Responder1 is a strict node
```

It finds the adapter indices itself (`linctl -l`) and needs gnome-terminal and the
installed lin-utils. A window stays open after Ctrl+C, so `linctl sleep` and
`linctl wakeup` can be run in the commander window.

## linscan

```bash
./build/linscan                  # ask the identifiers 00-3B, three times each
./build/linscan -i 20-2F -n 10   # a part of them, ten times
./build/linscan -P               # and the product identification of the nodes
```

Finds the frames an unknown LIN device answers. The adapter is the commander and
sends only headers; no data is written to the device.

```
  ID  PID  LEN  DATA                     CHECKSUM  ANSWERS
  21   61  [4]  4B E2 04 00              enhanced  3
  30   F0  [2]  A0 17                    enhanced  3  data changes
2 identifier(s) answered
```

| Option | Meaning |
| --- | --- |
| `-l`, `-a INDEX`, `-c CHANNEL`, `-b BITRATE` | as in linsend |
| `-i ID[-ID]` | identifiers to scan, in hex (default 00-3B) |
| `-n COUNT` | how many times to ask each identifier (default 3) |
| `-P` | also ask the node addresses 01-7D for the product identification |
| `-F` | do not listen for another commander before the scan |

The bus is listened to for half a second first: if another commander sends
headers, the scan does not start (use `lindump -T` there). A frame that the
device only receives does not show up, because nobody answers its header. Needs
the `frame-directions` feature.

`-P` reads the LIN Product Identification (LIN 2.2A 4.2.1): which supplier made the
node and which function it has. It takes about 10 s.

```
  NAD  SUPPLIER  FUNCTION  VARIANT
  01   4617      1F00      03
1 node(s) answered
```

Every node address (NAD) gets the request ReadByIdentifier 0 in frame 0x3C and answers
in 0x3D (4.2.6.1). It is a read request, the node changes nothing. Without `-P` only
headers are sent. The supplier numbers were assigned by the LIN Consortium, linscan
does not know the names. LIN 1.3 nodes have no product identification.

## lininfo

```bash
lininfo ../../doc/test_master_empty_slot.ldf
```

```
file:         ../../doc/test_master_empty_slot.ldf
LIN version:  2.1 (enhanced checksum)
bitrate:      19200 bit/s
master:       Master
slaves:       Slave1 Slave2

frames:
  ID  PID  NAME            PUBLISHER       LEN  INITIAL DATA
  10   50  MasterCmd       Master          [2]  11 22
  20   20  SlaveStatus     Slave1          [2]  (answered by the slave)
  ...

schedule tables (linsend -f FILE -S TABLE):
  Normal: 5 slot(s), cycle 50 ms
       10 ms  10  MasterCmd       master sends the data
       10 ms  30  Missing         request, slave answers
  ...

slave nodes (linsend -f FILE -N NODE):
  Slave1         20 SlaveStatus 21 SlaveLong
  Slave2         30 Missing 31 MissingLong
```

## linctl

```bash
./build/linctl info              # firmware, channels, tables, bitrates, bus state
./build/linctl sleep             # master: go-to-sleep command 3C 00 FF FF FF FF FF FF FF
./build/linctl wakeup            # wakeup pulse
./build/linctl stop              # stop the channel
./build/linctl -a 1 -c 0 info    # second adapter
```

Example of `linctl info`:

```
firmware:        0.3.0
hardware:        1
LIN channels:    1
schedule tables: 4 x 32 entries
bitrates:        1200 2400 4800 9600 10417 19200 20000 bit/s
features:        scheduling timestamp custom-bitrate bus-state listen-only frame-directions
device uptime:   0:12:41
lin0 state:      stopped, 0 frame(s) dropped
```

`sleep` and `wakeup` wait for the report of the adapter and print it. `wakeup`
sends one pulse; repeating it is up to the caller (LIN 2.2A 2.6.2).
