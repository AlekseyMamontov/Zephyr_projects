# HMI panel for a semi-automatic machine (STM32F072, Zephyr)

**English** | [Українська](README_uk.md)

<img src="boards/canmodule/can_tft_panel/img/tft_panel_white_min.webp" alt="CAN_TFT_panel" width="600">

<img src="boards/canmodule/can_tft_panel/img/TFT_panel_black_min.webp" alt="CAN_TFT_panel" width="600">

A CAN-connected operator panel for a machine with two heaters, a pneumatic cylinder and a product counter.
A 3.5" 8-bit TFT (R61581-class controller) driven directly from GPIO, three keys (UP / OK / DOWN), and an
STM32F072CB running Zephyr. The panel shows live temperatures from remote thermocouple modules, runs the
die/punch thermostats and the relay delay over CAN, counts products, and includes a built-in CAN frame viewer.

This repository is the Zephyr port of the original bare-metal (CMSIS) firmware and is now the only build. The UI code (widgets,
screens, fonts) is kept as is; hardware access (RCC, FLASH, bxCAN registers, SysTick, TIM7/TIM14) was replaced by
Zephyr drivers and kernel services.

## Features

- **Main screen**: die (matrix) and punch temperatures, product counter, cylinder state, hints for the keys
- **Thermostats** for the die and the punch: heating or cooling mode picked from the `on` / `off` thresholds,
  thermocouple fault handling (heater is switched off and the fault flag is kept until valid data returns)
- **Relay delay** (pneumatic cylinder) started by a CAN button frame, delay in 100 ms units
- **Product counter** driven by a CAN input frame
- **Program menu**: 6 plate presets and the custom mode "Налаштований"; settings: custom mode, thermocouple correction, CAN of the panel, CAN outputs; settings saved to flash (NVS) by "Зберегти та вийти"
- **Message terminal** (press UP on the main screen): `printk` output like a Linux console (boot banner, display model, CAN state, NVS), the machine keeps running
- **CAN frame viewer** (press DOWN on the main screen): one line per frame, `ID:02B D:8 7E 2F 5D 1E 50 BB E0 73`,
  standard (3 digits) and extended (8 digits) IDs, hardware vertical scrolling, received (`N`) and lost (`L`) counters
- **Link indicator**: while the CAN controller is error-passive or bus-off the bottom line shows `no can connect`
- **Heating / cooling icons** in the temperature fields, the field turns grey without a temperature (thermocouple break, no frames)
- **Machine stop**: in the menu and in the CANopen setup mode the heaters and the cylinder are off
- **CANopen SDO** for all settings (expedited, values work after "save" and a reset), heartbeat, NMT start / stop / pre-operational / reset
- **Interface language** Ukrainian / English, switched in the menu
- **Bus flood watch**: the busiest identifier is printed to the terminal, the ERROR sign turns yellow
- Node address and CAN bit rate are part of the settings (`Stanok.node_id`, `Stanok.can_speed`): from the menu they work at once,
  over SDO after "save" and a reset

## Hardware

| Part | Notes |
|---|---|
| MCU | STM32F072CB (128 KB flash, 16 KB RAM), HSE 8 MHz → PLL → 48 MHz |
| CAN | bxCAN on PB8 / PB9 |
| Display | 3.5" TFT, 8-bit parallel (data on `GPIOA->ODR` low byte, control lines on GPIOB), R61581-class controller |
| Keys | 3 buttons on PB0–PB2 (`gpio-keys`) |
| Watchdog | IWDG 2 s, fed only when both threads have run (see Threads) |
| Storage | 4 KB `storage_partition` (2 × 2 KB sectors) for NVS: settings, the 7 program slots, the active program |

The board definition is `boards/canmodule/can_tft_panel/` (based on the `usbcan_iso` board) and is found automatically
(no extra `BOARD_ROOT` needed).

## Build

Tested with Zephyr 4.5.99 (main), Zephyr SDK 1.0.1, GCC 14.3.

```
west build -b can_tft_panel app_panel -p always -- -DEXTRA_CONF_FILE="speed.conf;ramfunc.conf"
```

The optimisation level is chosen at build time and is not set in `prj.conf`. Always give one of the files
(otherwise Zephyr picks its default), and use `-p always` when you switch between variants:

| Variant | `EXTRA_CONF_FILE` | Notes |
|---|---|---|
| Fast | `speed.conf` | `-O2`, faster drawing |
| Fast + pixel code in RAM | `speed.conf;ramfunc.conf` | `CONFIG_TFT_RAMFUNC=y`, about 0.5 KB of RAM, the character and fill routines run from SRAM |
| Small | `size.conf` | `-Os`, smaller image, slower drawing |

Measured size with `speed.conf;ramfunc.conf` (two threads, terminal, display auto-detect, SDO, two languages): Flash 92 276 B (72.7% of the 124 KB code partition), RAM 13 136 B (80.2% of 16 KB).
`printk` is on (the Zephyr boot banner is off, the terminal prints its own short version line): there is no UART console, the output goes to the panel terminal (see Message terminal); this costs about 6 KB of flash and 1.5 KB of RAM (1 KB buffer, main stack 1536 B).

### Display controller

The controller is chosen at build time (Kconfig choice "TFT display controller"), R61581 by default:

| Controller | Option | Init sequence (`src/ui/tft_init_display.h`) |
|---|---|---|
| R61581 | `CONFIG_TFT_CONTROLLER_R61581=y` (default) | `init_r61581` |
| R61581, second sequence | `CONFIG_TFT_CONTROLLER_R61581_V2=y` | `r61581_v2` |
| ILI9486 | `CONFIG_TFT_CONTROLLER_ILI9486=y` | `init_ili9486` |
| ILI9488 | `CONFIG_TFT_CONTROLLER_ILI9488=y` | `init_ili9488` (register values from the Zephyr `ilitek,ili9488` driver) |
| ST7796S | `CONFIG_TFT_CONTROLLER_ST7796S=y` | `init_st7796s` (register values from the Zephyr shield `lcd_par_s035`, 8080 bus; gamma is panel specific) |

The ILI9488 and ST7796S sequences are not tested on hardware yet. Both use MADCTL 0x48 (portrait, BGR); the ST7796S
turns inversion on (0x21) as the Zephyr shield does — if the picture is a negative, use 0x20. Unused sequences are removed
by the linker, the image size does not change.

#### Auto-detect

With `CONFIG_TFT_CONTROLLER_AUTODETECT=y` (default) the controller ID is read at start-up and the matching sequence is sent;
the choice above is only the fallback for a display that does not answer:

| Command | Answer (after the dummy byte) | Controller |
|---|---|---|
| D3h (Read ID4) | `00 94 86` / `00 94 88` / `00 77 96` | ILI9486 / ILI9488 / ST7796S |
| BFh (Device Code Read, after B0h = 00h) | `01 22 15 81` | R61581 (the v2 sequence is kept when it was chosen at build time) |

The data bus PA0..PA7 is switched to input with pull-downs, RD (PB3) is pulsed; before that RST (PB7) gets a reset pulse
and 120 ms wait. A module with RD tied high answers zeros and gets the build-time choice. The result goes to the terminal:

```
Display ILI9486 (detected)
Display R61581 (default)
        D3 00 00 00 BF 00 00 00 00
```

The raw bytes of an unknown clone are printed too, so a sequence for it can be added. Code: `src/ui/tft_detect_controller.h`.

```
west build -b can_tft_panel app_panel -p always -- -DEXTRA_CONF_FILE="speed.conf;ramfunc.conf" -DCONFIG_TFT_CONTROLLER_ILI9486=y
```

or put the line into `prj.conf`, or pick it in `west build -t menuconfig`. All controllers run 320x480 portrait
with the same scroll commands.

In the ILI9486 sequence the Memory Access Control (36h) value was changed from 0x28 to 0x48:

```c
// before:
//Memory Access Control
0x36,1,0x28,

// after:
//Memory Access Control: portrait 320x480 like the R61581 (MX), BGR order; MV (B5) must stay 0 for scrolling.
//If red and blue are swapped on a given module, use 0x40 (RGB order).
0x36,1,0x48,
```

0x28 sets MV (row/column exchange): the picture turns into 480x320 landscape, while the whole panel UI is laid out
for 320x480 portrait, and hardware scrolling of the CAN frame viewer does not work with MV set. 0x48 gives the same
orientation as 0x40 of the R61581, with the BGR colour order that ILI9486 modules usually have.

What to check on a real ILI9486 module:

1. Colours — if red and blue are swapped, use 0x40 instead of 0x48.
2. Inversion — some ILI9486 modules show a negative picture; then replace 0x20 (Display Inversion OFF) with 0x21.
3. Scrolling in the CAN frame viewer.

## Project layout

| Path | Purpose |
|---|---|
| `src/main.c` | Zephyr glue: `panel_early_init` (GPIO, default settings), CAN (bit rate, filters from `Stanok`, receive callback `rx_cb` into a 128-frame `k_msgq`), IWDG, NVS, `k_timer` 100 ms (relay, was TIM7 500 ms) and 5 ms (keys, was TIM14), then `panel_main()` (interface thread; the process thread `hw` is started from it, see Threads) |
| `src/canopen_sdo.c`, `.h` | CANopen SDO server, expedited, see CANopen SDO |
| `src/slot_panel.h` | programs (slots 0..6) built into the firmware |
| `src/terminal.c` | message terminal: `printk` → RAM ring buffer (`arch_printk_char_out`), read by the terminal screen |
| `src/panel.c` | panel logic: screens, thermostats, relay delay, counter, frame viewer, settings screens, NVS, SDO object dictionary, languages (ported from the bare-metal firmware, now edited directly) |
| `src/ui/*.h` | UI code: `tft_panel_8bit.h` (driver, byte-code widget interpreter, scrolling), `tft_widgets.h` (screens and widgets), `tft_screens.h`, `CANOpen.h`, `fonts.h` |
| `boards/canmodule/can_tft_panel/` | board files (devicetree, defconfig), photos in `img/` |
| `doc/` | notes (design ideas, L431), `doc/screens/` - screens rendered by the host model of the display |
| `Kconfig`, `speed.conf`, `size.conf`, `ramfunc.conf` | application options and build variants |
| `tools/scroll_test/` | host-side tests of the display code (see Tests) |

### What was replaced in the panel code

Register-level RCC / FLASH / bxCAN access and the CEC_CAN handler (NMT is now handled when the receive queue is read),
SysTick (`tft_pause_ms`), `CAN_transmit` (now `can_send` with a callback, otherwise the main loop blocks without a
bus and the IWDG resets the module), TIM7 / TIM14 (now `k_timer`). `struct CAN_frame` got an `ext` flag (1 = extended ID).
Everything else is unchanged.

## Threads

The panel code is split into two halves, `hw_step` and `ui_step` in `src/panel.c`:

| Half | Thread | Priority | Does |
|---|---|---|---|
| process (`hw_step`) | `hw` (1 KB stack) | 5 | CAN frame parsing, thermostats, relay, PDO, SDO requests, NMT, heartbeat, flood watch, machine stop, re-enabling heaters after the viewer |
| interface (`ui_step`) | main | 7 (`CONFIG_MAIN_THREAD_PRIORITY`) | keys, menus, drawing, frame viewer (the only user of the TFT) |

- `panel_lock()` (a `k_mutex`) is held by the process half during every pass and by the interface half while a key handler runs
  (it changes settings and thermostat state). Drawing does not hold the lock.
- While the viewer is open `hw_step` does nothing (the viewer reads the frames itself), the thread sleeps.
- The watchdog is fed by `panel_alive()` only when both halves have run since the last feed.
- `dynamic_build_widgets` decrements the widget `status` before drawing, so a redraw request set by the process thread meanwhile is not lost.

## Output refresh and heartbeat

The PLC outputs (die heater, punch heater, cylinder) are commanded on change. If the PLC resets (watchdog, brown-out
during a mains sag) its outputs come up off while the panel still believes the heaters are on. So `outputs_state_refresh()`
sends the wanted state of all three outputs again every second (with the value + mask command this is harmless), and
`heartbeat_transmit()` sends the heartbeat 0x700 + node (0x701) every second (period: SDO 0x1017) with the NMT state, in the viewer too.
The PLC (`plc-can`) switches its outputs off when this heartbeat stops for 3 s.

Under bus errors a refresh frame and a state change of the same output can leave in the wrong order (the bxCAN driver
sends frames with the same identifier in mailbox order); the next refresh, one second later, repairs it.

## Temperature faults

| Screen | Cause | Thermostat |
|---|---|---|
| `---` | thermocouple open: the PLC sends 0xFFFF (anything above 999 counts) | heater off, no ON until valid data |
| `CAn` | no temperature frame for 3 s (`TEMPERATURE_TIMEOUT_MS`), also at start-up until the first frame | heater off, no ON until valid data |

The timeout restarts when the viewer is closed (frames are not processed while it is open).

## Display driver

### Widget byte code

Widgets are strings of bytes interpreted by `tft_print_widget`: bytes `>= 0x20` are printed, `FUNC` (0x1B) starts a command
(cursor, colours, font, scrolling, calls to other widgets). Dynamic widgets are redrawn by `dynamic_build_widgets`.
New commands: `SCROLL_ON` / `SCROLL_OFF`, `SCROLL_LINE`, `SCROLL_NEXT`, and the single byte `SKIP` (0x01) that skips a cell
without drawing and advances the cursor.

### Hardware scrolling

Vertical scrolling of the controller (commands 33h set scroll area, 37h set scroll start; identical on R61581 and ILI9488/9486).

- `fSCROLL_ON` / `fSCROLL_OFF` enable and disable it for a widget window
- `fSCROLL_LINE` scrolls the window up by one text line and clears the new bottom line, `fSCROLL_NEXT` scrolls without
  clearing (the new text must cover the whole line, spaces included). New text is always written to the bottom line
- the usual `tft_terminal_print` works in a scrolling window too (the window scrolls itself at the bottom edge)
- limits: the window must span the full display width, one scroll area per display, text only (no sprites) in that window,
  MADCTL (36h) bit B5 must be 0

### Drawing speed

- `tft_write_char_fast` is chosen by `tft_put_char` when the font and background colours both have equal high and low bytes
  (for example white on black): one bus write and four WR strobes per pixel instead of six writes
- `tft_fast_fill_window` uses the same trick for fills (256 such colours, e.g. `0x0000`, `0xFFFF`, `0x4A4A`, `0xB5B5`, `0xE0E0`)
- a space in `tft_terminal_print` is drawn as a fast cell fill
- flash prefetch is on by default in Zephyr for F0 (`CONFIG_STM32_FLASH_PREFETCH`); `panel_early_init` also sets `PRFTBE` explicitly

## Menu

Main screen → OK opens the menu. UP/DOWN move the cursor (held: repeat after 400 ms every 100 ms), OK runs the item.
The menu is left only through "Зберегти та вийти" or "Вийти" (or by choosing a program), so a stray OK does not close it.

| Item | OK |
|---|---|
| 6 plates, "Налаштований" | apply the program (thermostat thresholds, relay delay), product counter to 0, back to the main screen |
| Налаштований режим | settings screen of the custom mode (below) |
| Корекція термопар | thermocouple correction screen (below) |
| CAN панелі | CAN settings screen (below) |
| CAN виходи | CAN outputs screen (below) |
| SDO | "У роботі": SDO while the machine works — вимк. / чит. / повн. (see CANopen SDO) |
| Мова / Language  UA | OK switches the interface between Ukrainian (UA) and English (EN) at once, the menu stays open; saved with "Зберегти та вийти" |
| Зберегти та вийти | writes the settings to flash (NVS) and leaves the menu; the terminal shows `NVS     saved (writes N)` |
| Вийти | leaves the menu; changes stay in RAM until a reset (the terminal says `MENU    exit: changes not saved`) |

### Custom mode settings

| Field | Range | Step (held > 2 s) |
|---|---|---|
| Матриця вкл. / викл. | 0..999 °C | 1 (10) |
| Пуансон вкл. / викл. | 0..999 °C | 1 (10) |
| Затримка, с | 0.1..60.0 s (relay timer 100 ms) | 0.1 s (1 s) |

UP/DOWN choose a row, OK starts editing (the row turns red, hint `+/-  OK - готово`), UP/DOWN change the value, OK ends editing.
"Назад" returns to the menu; when the custom mode is the active program its new values are used as soon as the menu
is left (the machine is stopped while the menu is open), the product counter is not reset. Settings change in RAM at once; "Зберегти та вийти" writes them to flash.

### Machine at work / stopped

The machine works only in the NMT state Operational and with the main screen or the message terminal open. When the menu
is opened (all settings screens too), in the setup mode (Pre-operational) and in Stopped the machine is stopped: both
thermostat outputs and the cylinder relay are switched off (OFF is repeated every second), the machine button is ignored.
Temperatures are still received. After returning the thermostats decide by temperature, the cylinder waits for a new
press (a press made while stopped does not count). Terminal: `MACHINE stopped (menu or setup)`, `MACHINE at work`.

### Heating or cooling

The thresholds choose the mode: `on < off` heating, `on > off` cooling (refrigerator), equal - switched off. The mode is
shown so that swapped thresholds are seen at once:

- main screen, an icon in the top left corner of the matrix and punch temperature fields (left of the digits, inside
  the frame): heater plate with heat waves for heating, snowflake for cooling; red / light blue while the output is on,
  grey while it is off, no icon when switched off. The top right corner of the field shows "°C" (grey). The icons are the codes 0x80..0x83 of `console18pt` (two cells each; 0x84..0x85 is a flame, in the font but not used yet);
- screen "Налаштований режим", rows under "Назад": follows the thresholds while they are edited;
- terminal: `THERMO  matrix: cooling`.

### No temperature: grey field

Thermocouple break (`---`) or no temperature frames for 3 s (`CAn`): the thermostat switches its heater off, and the
matrix or punch field turns grey (frame, title bar, on/off lines, digits, icon) until a valid temperature comes back.
The grey frames are `*_code_block_grey` in `ui/tft_widgets.h` (the frame macros take the colours as arguments),
chosen by `frame_state_select()` in `panel.c`.

### Bus flood watch

Normal traffic to the panel is a few frames a second. The process thread counts the received frames per identifier;
above 200 frames a second the busiest identifier is printed to the terminal once a second, and the end of it too:

```
CAN     flood 0x283 1520/s
CAN     flood over
CAN     rx lost 37
```

`rx lost` - frames that did not fit into the receive queue. Typical causes: a test script or a log replay on a PC,
a PLC that sends in a loop. During a flood the process thread yields at least every 16 frames, so the keys and the
terminal keep working (without it the interface thread would starve and the watchdog would reset the panel).
While flooded the ERROR sign on the main screen is yellow.

### Interface language

Every text of the interface exists in Ukrainian and in English: menu items, plate names, screen titles, hints, the
labels of the settings fields (13 characters each, `label` / `label_english`) and the values (вимк./чит./повн. —
off/read/full). The widgets are in RAM, so `language_apply()` only points each widget at the text of the chosen language
(`language_widget_texts[]` in `panel.c`); the texts stay in flash. The frames of the main screen (Матриця / Matrix,
Пуансон / Punch, Виробів / Products, Інфо / Info) are macros (`MATRIX_CODE_BLOCK_FRAME` and others in
`ui/tft_widgets.h`): one frame, two titles of the same length. The menu line "Мова / Language" is the same in both
languages, so it can be found by anyone. The terminal is in English always. Kept in `Stanok.language`, SDO 0x2041.

### Settings in flash (NVS)

Read once at start-up, before CAN starts, so node-ID, bit rate and the CAN inputs/outputs saved last take effect
after a reset. Written only by "Зберегти та вийти" and by the CANopen "save" command (0x1010). NVS writes
a record only when it changed, so pressing it without changes does not wear the flash.

| NVS id | Contents |
|--------|----------|
| 1 | header {version, size} + `Stanok`: thresholds, relay delay, thermocouple corrections, CAN inputs/outputs, node-ID, bit rate, heartbeat period, SDO at work, language, write counter |
| 2 | the 7 program slots (`struct plate_slot`, defaults in `src/slot_panel.h`: plates 0..5, 6 = "Налаштований") |
| 3 | the active program |

A record of another version or size (new firmware with a changed `Stanok`) is ignored and the defaults are used.
Not stored: the product counter and the runtime state (heater on, faults).

### Thermocouple correction

| Field | Range | Step (held > 2 s) |
|---|---|---|
| Матриця, C / Пуансон, C | -50..+50 °C | 1 (5) |

Added to every received temperature (a break, 0xFFFF, stays a break), the result is limited to 0..999.

### CAN of the panel

<a href="https://youtube.com/shorts/0nObuK0PdV8">
  <img src="https://img.youtube.com/vi/0nObuK0PdV8/hqdefault.jpg" width="600" alt="CAN Bus Scan Test: STM32F072 + Zephyr RTOS">
</a>


| Field | Range | Meaning |
|---|---|---|
| Node-ID | 1..127 | CANopen address of the panel (heartbeat 0x700 + ID) |
| Швидкість | 500 / 1000 | kbit/s |
| T матр. ID / біт / довж. | 0x001..0x7FF / 0..63 / 1..32 | matrix temperature: frame, first bit, length in bits |
| T пуан. ID / біт / довж. | the same | punch temperature |
| Лічильн., Пневмо, Кнопка, 230В: ID / біт | 0x001..0x7FF / 0..63 | one input bit in the frame |

Bit number = byte × 8 + bit in the byte (the 8 data bytes are one 64-bit little-endian value). The 64-bit masks and bit offsets
of `Stanok` are made from these numbers; a field that would end past bit 63 is shortened. When "Назад" finds a change, the node-ID
identifiers, the bit rate and the receive filters are applied at once (CAN is restarted, a terminal line `CAN ... (new)`).
"230В" is stored only, the panel does not show it yet. A temperature frame is accepted when its DLC covers the field.

### CAN outputs

| Field | Range | Default |
|---|---|---|
| Нагр.матр. ID / біт | 0x001..0x7FF / 0..7 | 0x203 / 0 (matrix heater) |
| Нагр.пуан. ID / біт | the same | 0x203 / 1 (punch heater) |
| Циліндр ID / біт | the same | 0x203 / 2 (cylinder relay) |

The panel commands the PLC outputs with the frame "byte 0 value, byte 1 mask":
`on = (1 << bit) | (1 << bit) << 8`, `off = (1 << bit) << 8`. When "Назад" finds a changed mapping, the old output is
switched off once (nothing stays on at the PLC), the new frames are built and a terminal line `CAN     output 0x203 bit 1`
is printed; the 1 s output refresh then sends the current state to the new output.

Keys: `key_sample()` in `panel.c` — debounced (4 samples = 20 ms pressed, then 20 ms released, as in the original firmware; contact bounce between them is ignored), a press is reported on release; UP and DOWN repeat while held,
after 2 s with `KEY_FAST`; the release that ends a repeat is not reported again.

## CANopen SDO (settings over CAN)

Expedited SDO only (1..4 bytes): requests `0x600 + node`, replies
`0x580 + node` (node 1: 0x601 / 0x581). Segmented and block transfers get the abort 0x05040001.

Setup mode: the master sends NMT "enter pre-operational" `000: 80 01` (or `80 00` for all nodes), SDO answers in full;
`000: 01 01` (start) returns to work (Operational, the state after power-up). At work SDO answers as chosen in the menu
"SDO" → "У роботі":

| Value | At work (Operational) |
|-------|-----------------------|
| вимк. (default) | no reply at all, the terminal shows `SDO  -- no reply (SDO off at work)` |
| чит. | reads only, a write gets the abort 0x08000022 (device state) |
| повн. | reads and writes |

In Stopped there is never a reply. The choice is saved with "Зберегти та вийти" like the other settings. NMT state changes
are printed too (`NMT     pre-operational (setup)`, `NMT     operational (work)`); the heartbeat carries the state
(0x7F / 0x05). In the setup mode the machine is stopped (see "Machine at work / stopped"). The panel is the control module: measured values
(temperatures, inputs) are objects of the PLC module, the panel dictionary has only its settings.

| Object | Type | Contents | Takes effect |
|--------|------|----------|--------------|
| 0x1000 | u32 ro | device type = 0 (no profile) | |
| 0x1001 | u8 ro | error register, bit 0 - thermocouple fault | |
| 0x1008 | str ro | device name "HMI1" | |
| 0x100A | str ro | software version "1.0" | |
| 0x1010:1 | u32 rw | write "save" (0x65766173): all settings to flash, like "Зберегти та вийти" | |
| 0x1011:1 | u32 rw | write "load" (0x64616F6C): saved settings deleted | after reset (defaults) |
| 0x1017 | u16 rw | heartbeat period, ms (0 - off), default 1000 | after save + reset |
| 0x1018:1..4 | u32 ro | identity: vendor 0, product 0xF072, revision 0x00010000, serial = UID0 ^ UID1 ^ UID2 | |
| 0x2000..0x2006 | | programs, slot 0..6 (6 = "Налаштований"); defaults in `src/slot_panel.h` | after save + reset |
| :1 / :2 | u16 rw | matrix on / off, °C (0..999) | |
| :3 / :4 | u16 rw | punch on / off, °C | |
| :5 | u16 rw | relay delay ×100 ms (1..600) | |
| 0x2010 | u8 rw | active program, slot 0..6 (read 0xFF - none); the product counter is not reset | after save + reset |
| 0x2020:1 / :2 | i16 rw | thermocouple correction of the matrix / punch, °C (-50..+50) | after save + reset |
| 0x2030:1 / :2 | u8 rw | node-ID (1..127) / bit rate (0 - 500, 1 - 1000 kbit/s) | after save + reset |
| 0x2031 / 0x2032 | | temperature of the matrix / punch: :1 frame ID (u16), :2 start bit, :3 length (u8) | after save + reset |
| 0x2033..0x2036 | | counter, cylinder, button, mains 230 V: :1 frame ID (u16), :2 bit 0..63 (u8) | after save + reset |
| 0x2037..0x2039 | | outputs matrix heater, punch heater, cylinder relay: :1 frame ID (u16), :2 output bit 0..7 (u8) | after save + reset |
| 0x2040 | u32 rw | product counter (write 0 - reset) | at once |
| 0x2041 | u8 rw | interface language (0 - Ukrainian, 1 - English) | after save + reset |

Sub-index 0 of every record gives the number of sub-indexes. A setting written over SDO goes only to a copy for the next
start (`next_start_*` in `panel.c`) and is read back from it; the running panel keeps its values. The way of a setting:

1. `000: 80 01` - setup mode, the machine stops;
2. write the objects;
3. 0x1010:1 = "save" - the copy goes to flash;
4. `000: 81 01` (NMT reset node) or power off/on - the panel starts with the new settings. The outputs are switched off
   before the restart.

`000: 01 01` without a reset returns to work with the old values. A change of the same setting in the menu replaces the
value in the copy; "Зберегти та вийти" saves the whole copy, so SDO values not saved yet are saved with it.

"save" and "load" write the flash in the interface thread; the SDO reply comes from there when the write is done
(a request in between gets the abort 0x08000022). Wrong signature: abort 0x08000020.

Terminal: two lines per transfer, the request as raw bytes and the decoded reply.
The process thread only copies the frames into an 8-entry log, the interface thread prints them:

```
SDO  rx 2B 00 20 01 D2 00 00 00
SDO  tx 2000:01 written
SDO  rx 40 20 20 01 00 00 00 00
SDO  tx 2020:01 = -10 (0xFFF6)
SDO  rx 40 50 20 00 00 00 00 00
SDO  tx 2050:00 abort 06020000
```

The server does work only when a request arrives (one extra receive filter), so it does not load the processor;
it takes about 6 KB of flash. Server: `src/canopen_sdo.c/.h`
(generic, no panel code), dictionary: `panel_object_dictionary[]` in `src/panel.c`.

## Message terminal

- Open with UP on the main screen, leave with OK. The process half keeps running (thermostats, relay, counter): the machine works
- Everything printed with `printk()` is kept in a RAM ring buffer (`CONFIG_PANEL_TERMINAL_BUFFER_SIZE`, 1024 bytes, power of two) from the very start;
  on opening the screen shows what is still in the buffer (from a line start), then new text as it arrives. The oldest text is overwritten
- `src/terminal.c` defines Zephyr's weak `arch_printk_char_out()`: no UART is needed; the buffer is written with interrupts locked, so `printk` works from any thread or ISR
- Screen: the same page as the CAN frame viewer (title and hint 18 pt, scroll area `console8pt`, 40 columns, 39 lines); `\n` starts a new line, long lines wrap, `\r` is ignored, `\t` is a space
- Printed at start-up, one line each, 40 columns (label of 8 characters, then the value); after that every CAN controller state change
  (`OK`, `warning`, `error-passive`, `bus-off`, error counters, `x2` = changed twice since the last line); `NVS` when nothing is
  saved yet or the mount fails:

```
Zephyr  RTOS 4.5.99
MCU     STM32F072XB, 48 MHz, 128 KB
UID     002A0018 5943570E 20363638
CAN     500 kbit/s, node-ID 0x01
Display R61581 (detected)
CAN     error-passive TX 0 RX 255 x2
```

Other lines: `NMT` (state changes), `MACHINE` (stopped / at work), `THERMO` (mode of a thermostat when a program is applied),
`SDO` (requests and replies), `CAN     flood` (see Bus flood watch).

Menu actions are logged too, so the changes can be checked: every changed value when its editing ends with OK,
the chosen program, saving and leaving without saving:

```
MENU    Матриця вкл.   200 ->   210
MENU    slot 6: 210/205 200/205, 3.5 s
NVS     saved (writes 3)
MENU    exit: changes not saved
```


## CAN frame viewer

- Open with DOWN on the main screen, leave with OK. On entry the heaters and the relay are switched off once (the process is not
  serviced while the viewer is open), heaters that were on come back after leaving, the relay is not restored (it starts again from its button)
- While the viewer is open all bus frames are accepted (`panel_view_can(1)`: accept-all standard and extended filters)
- Scroll area: `console8pt` (8×11), window y 24..455, 39 lines of 11 px = 429 px, a fixed bottom area of 27 px (hint line 24 px),
  3 px unused; title and hint stay 18 pt
- Line format: `ID:` on a dark blue background and `D:` on a dark green one (colours in `VIEW_CAN_COLOR_*`, both with equal bytes so they use the fast path),
  bytes separated by spaces when the line fits
- Extended frames always show 8 ID digits, even for IDs below 0x7FF (`0000002B`); standard frames show 3
  (the `ext` flag is filled in `zephyr_read_can` from `CAN_FRAME_IDE`)
- Title counters `N:00000 L000`: `N` frames received since entering, `L` frames lost (receive queue full, capped at 999)

### Measured throughput

Bench tests with `cangen` on a PC adapter, standard ID `02B`, 8 data bytes:

| Test | Result |
|---|---|
| `cangen can0 -I 02B -L 8 -g 10 -n 1000 -p 10` (about 100 frames/s) | `N 1000  L 000` |
| `cangen can0 -I 02B -L 8 -g 2 -n 1000 -p 10` (about 500 frames/s), `speed.conf` and `speed.conf;ramfunc.conf` | `N 1000  L 000` |
| extended ID, `cangen can0 -e -I 4040400 -L 8 -g 20 -n 500 -p 10` | no losses |

For reference, the first version (two lines per frame, 18 pt, `-Os`) handled about 66 frames/s. The panel should show every frame
on a typical machine bus (tens of frames per second); a car bus at 500 kbit/s carries a few thousand frames per second and is too fast to follow line by line.

## Tests

Host-side tests (gcc, the real code from the headers is compiled against a model of the display controller):

```
python3 tools/scroll_test/run.py        # scrolling: several window configurations, frame line output, ID of 3 and 8 digits, DLC 0..8, buffer overrun check
python3 tools/scroll_test/fill_test.py  # bus byte stream of tft_fast_fill_window
python3 tools/scroll_test/char_test.py  # bus byte stream of tft_write_char / tft_write_char_fast
```

The tests catch intentional breakage of the code (checked by mutation). They do not replace testing on the board.

## TODO

- After leaving the menu a heater that was on stays off until the temperature drops below "on" (inside the hysteresis)
- SDO 0x1017 accepts any heartbeat period; the PLC switches its outputs off after 3 s without heartbeat, so 0 or more than 3000 ms stops the machine
- Race on the relay `stat` between the `k_timer` (ISR) and the main loop (same as before between TIM7 and `main`)
- Optional: draw a whole text line in one window to speed the display up further (estimated, not measured)

## Known notes

- `tft_widgets.h`, `matrix_temp[]` / `punch_temp[]`: the initial temperature text is `0x30` ("0"), a space (`0x20`) was agreed instead (on screen `CAn` is shown until the first frame anyway)
- `console18pt` (menus, titles, hints): ASCII, Cyrillic and Є Ї є ї rendered from DejaVu Sans Mono 22 px (regular, stems 2 px as before), monochrome, centred in the 16×24 cell, baseline unchanged (row 18); caps 16 rows, x-height 12. Icons, arrows (0x97 down arrow added) and box drawing are the original glyphs; frame corners 0xA3, 0xA4, 0x9D, 0x9E are redrawn as circle arcs (radius 8 / 9 px); thermostat icons 0x80..0x85 added
- `console8pt` (CAN frame viewer): digits, Latin and Cyrillic capitals redrawn 5×9 on rows 0..8, all glyphs centred in the 8×11 cell (column 0 is the gap); box-drawing 0xB0..0xBB unchanged
- `number32pt` now has the glyphs `-`, `C`, `A`, `n` at codes 0x40..0x43 (after the icons 0x3A..0x3F), so `---` and `CAn` are visible
