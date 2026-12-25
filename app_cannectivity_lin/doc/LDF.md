# LDF files: structure and the test files

**English** | [Українська](LDF.uk.md)

An LDF (LIN Description File) describes one LIN cluster: its speed, the nodes,
the signals, the frames that carry them and the schedule tables of the master.
CANgaroo and the lin-utils tools (`linsend -f`, `lindump -f`, `lininfo`) read
the same files.

## Test files in this folder

| File | Schedule tables | What it tests |
| --- | --- | --- |
| `test_two_adapters.ldf` | `Normal` (2 slots, 100 ms) | the simplest master + slave test with two adapters |
| `test_master_empty_slot.ldf` | `Normal` (5 slots, 50 ms) | slots without an answer must not delay the next frame |
| `test_commander_3_responders.ldf` | `Normal` (4 slots, 80 ms) | one commander and three responders, signals with physical values |
| `test_monitor_lengths.ldf` | `Fast` (10 ms slots), `Slow` (50 ms slots) | the monitor finds the length of responses of 1..8 bytes |

```bash
lininfo test_master_empty_slot.ldf                         # what the file describes
linsend -a 1 -f test_master_empty_slot.ldf -S Normal       # adapter 1 is the master
linsend -a 0 -f test_master_empty_slot.ldf -N Slave1       # adapter 0 is Slave1
lindump -a 0 -T -f test_monitor_lengths.ldf                # monitor with frame names
```

## Structure of an LDF

The sections below are in the order they usually have. Comments are
`/* ... */` and `// ...`. Numbers are decimal or `0x` hex.

### Header

```
LIN_description_file;
LIN_protocol_version = "2.1";
LIN_language_version = "2.1";
LIN_speed = 19.2 kbps;
```

| Line | Meaning |
| --- | --- |
| `LIN_description_file;` | marks the file as an LDF |
| `LIN_protocol_version` | `"1.3"` = classic checksum (data only); `"2.0"`, `"2.1"`, `"2.2"` = enhanced checksum (PID + data) |
| `LIN_language_version` | version of the LDF syntax, usually the same as the protocol |
| `LIN_speed` | bus bitrate in kbit/s: 19.2, 10.417, 9.6 ... |

The diagnostic frames 0x3C and 0x3D always use the classic checksum.

### Nodes

```
Nodes {
  Master: Master, 5 ms, 0.1 ms;
  Slaves: Slave1, Slave2;
}
```

- `Master: name, time base, jitter;` — one master. The time base is the tick
  of the schedule (slot delays are multiples of it), the jitter is how late a
  header may start.
- `Slaves: name, name ...;` — all slave nodes.

The names are free; they are used in `Signals` and `Frames` as publisher and
subscribers, and in `linsend -N NODE`.

### Signals

```
Signals {
  MasterCmd_0:   8, 0x11, Master, Slave1;
  SlaveStatus_0: 8, 0xA5, Slave1, Master;
}
```

`name: size in bits, initial value, publisher, subscriber, subscriber ...;`

- size: 1..16 bits for a scalar signal, 8..64 (whole bytes) for a byte array;
- initial value: the value before the application writes one. A byte array
  has a list: `ArraySignal: 16, {0x12, 0x34}, Slave1, Master;`
- publisher: the node that sends the signal; subscribers: the nodes that use it.

The test files use one 8-bit signal per byte, so the initial values are the
frame data byte by byte.

### Frames

```
Frames {
  MasterCmd: 0x10, Master, 2 {
    MasterCmd_0, 0;
    MasterCmd_1, 8;
  }
}
```

`name: identifier, publisher, length in bytes { signal, bit offset; ... }`

- identifier: 0x00..0x3B for normal frames (0x3C/0x3D are diagnostics, 0x3E/0x3F reserved);
- publisher: who sends the **response** (the data). The master always sends
  the header; if the publisher is a slave, that slave answers it;
- length: 1..8 bytes;
- every signal is placed at a bit offset, least significant bit first:
  offset 0 = bit 0 of byte 0, offset 8 = byte 1, offset 12 = upper half of byte 1.

Example: two signals, `a` of 4 bits = 0x5 at offset 0 and `b` of 12 bits =
0xABC at offset 4, give the bytes `C5 AB`.

Bits not covered by a signal are sent as 1 (recessive).

### Node attributes

```
Node_attributes {
  Slave1 {
    LIN_protocol = "2.1";
    configured_NAD = 0x01;
    initial_NAD = 0x01;
    product_id = 0x0000, 0x0000, 0;
    P2_min = 50 ms;
    ST_min = 0 ms;
    N_As_timeout = 1000 ms;
    N_Cr_timeout = 1000 ms;
    configurable_frames {
      MasterCmd;
      SlaveStatus;
    }
  }
}
```

Data for diagnostics and node configuration: the node address (NAD), the
supplier and function ID, timings of the transport layer and the frames that
can be configured. lin-utils skip this section.

### Schedule tables

```
Schedule_tables {
  Normal {
    MasterCmd   delay 10 ms;
    SlaveStatus delay 10 ms;
  }
}
```

`frame delay N ms;` — the master sends the header of the frame and waits N ms
before the next entry (the length of the slot). After the last entry the
table starts again. The cycle is the sum of the delays.

An entry can also be `MasterReq` (diagnostic request 0x3C), `SlaveResp`
(diagnostic response 0x3D) or a configuration command such as
`AssignNAD { ... }`. In `linsend -S` a `MasterReq` slot stays silent (the LDF has no
request to send) and `SlaveResp` reads 8 bytes. A table with configuration
commands or event triggered frames cannot be run.

A slot must be long enough for the frame: at 19200 bit/s an 8-byte frame takes
up to about 9 ms, so 10 ms is the shortest safe slot for 8 bytes.

### Other sections

| Section | Contents |
| --- | --- |
| `Diagnostic_signals`, `Diagnostic_frames` | the signals of 0x3C/0x3D |
| `Sporadic_frames`, `Event_triggered_frames` | frames sent only on change / collected from several slaves |
| `Signal_encoding_types` | how a raw value is shown: physical range, factor, offset, unit, names of values |
| `Signal_representation` | which encoding type each signal uses |

lin-utils skip these sections, except the names of the sporadic and event
triggered frames (a sporadic slot stays silent); CANgaroo uses the encoding types to show
physical values.

## What lin-utils use

| Tool | Uses |
| --- | --- |
| `lininfo FILE` | nodes, frames with their initial data, schedule tables, shown as text |
| `linsend -f FILE -S TABLE` | `LIN_speed`, `LIN_protocol_version`, frames, initial values, the table |
| `linsend -f FILE -N NODE` | the frames published by the node with their initial values, and the frames it subscribes to |
| `lindump -f FILE` | `LIN_speed`, frame names and lengths |
| `lindump -w FILE` | writes a draft LDF from the bus (see the lin-utils README) |

## Writing a new test file

1. Copy `test_two_adapters.ldf`.
2. In `Nodes` list the slaves you need.
3. Add one signal per byte (8 bits, initial value = the data you want to see).
4. Add a frame per identifier: publisher `Master` for data the master sends,
   a slave name for data the slave must answer.
5. Put the frames into a schedule table with a delay of at least 10 ms.
6. Check it with `lininfo FILE`.
