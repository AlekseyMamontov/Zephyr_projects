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
- **Program menu**: 6 plate presets and the custom mode "Налаштований"; settings: custom mode, thermocouple correction, CAN of the panel; NVS storage (to do)
- **Message terminal** (press UP on the main screen): `printk` output like a Linux console (boot banner, display model, CAN state, NVS), the machine keeps running
- **CAN frame viewer** (press DOWN on the main screen): one line per frame, `ID:02B D:8 7E 2F 5D 1E 50 BB E0 73`,
  standard (3 digits) and extended (8 digits) IDs, hardware vertical scrolling, received (`N`) and lost (`L`) counters
- **Link indicator**: while the CAN controller is error-passive or bus-off the bottom line shows `no can connect`
- Node address and CAN bit rate are part of the settings (`Stanok.node_id`, `Stanok.can_speed`); changing them takes effect at restart

## Hardware

| Part | Notes |
|---|---|
| MCU | STM32F072CB (128 KB flash, 16 KB RAM), HSE 8 MHz → PLL → 48 MHz |
| CAN | bxCAN on PB8 / PB9 |
| Display | 3.5" TFT, 8-bit parallel (data on `GPIOA->ODR` low byte, control lines on GPIOB), R61581-class controller |
| Keys | 3 buttons on PB0–PB2 (`gpio-keys`) |
| Watchdog | IWDG, fed from the main loop |
| Storage | 4 KB `storage_partition` for NVS (mounted, not used yet) |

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

Measured size with `speed.conf;ramfunc.conf` (two threads, terminal, display auto-detect): Flash 72 640 B (57.2% of the 124 KB code partition), RAM 11 808 B (72.1% of 16 KB).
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
with the same scroll commands. The run-time display switch over CAN (command 9) still works as before.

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
| `src/main.c` | Zephyr glue: `panel_early_init` (GPIO, default settings), CAN (bit rate, filters from `Stanok`, receive callback `rx_cb` into a 128-frame `k_msgq`), IWDG, NVS, `k_timer` 500 ms (relay, was TIM7) and 5 ms (keys, was TIM14), then `panel_main()` (interface thread; the process thread `hw` is started from it, see Threads) |
| `src/terminal.c` | message terminal: `printk` → RAM ring buffer (`arch_printk_char_out`), read by the terminal screen |
| `src/panel.c` | panel logic: screens, thermostats, relay delay, counter, frame viewer (ported from the bare-metal firmware, now edited directly) |
| `src/ui/*.h` | UI code: `tft_panel_8bit.h` (driver, byte-code widget interpreter, scrolling), `tft_widgets.h` (screens and widgets), `tft_screens.h`, `CANOpen.h`, `fonts.h` |
| `boards/canmodule/can_tft_panel/` | board files (devicetree, defconfig) |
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
| process (`hw_step`) | `hw` (1 KB stack) | 5 | CAN frame parsing, thermostats, relay, PDO, re-enabling heaters after the viewer |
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
`heartbeat_transmit()` sends the heartbeat 0x700 + node (0x701) every second with the NMT state, in the viewer too.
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
| Зберегти та вийти | for now the same as "Вийти" (NVS storage is the next step) |

### Custom mode settings

| Field | Range | Step (held > 2 s) |
|---|---|---|
| Матриця вкл. / викл. | 0..500 °C | 1 (10) |
| Пуансон вкл. / викл. | 0..500 °C | 1 (10) |
| Затримка, с | 0.1..60.0 s (relay timer 100 ms) | 0.1 s (1 s) |

UP/DOWN choose a row, OK starts editing (the row turns red, hint `+/-  OK - готово`), UP/DOWN change the value, OK ends editing.
"Назад" returns to the menu; when the custom mode is the active program its new values are applied at once
(without resetting the product counter). All settings are kept in RAM until NVS storage is added.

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

Keys: `key_sample()` in `panel.c` — a press is reported on release (as before); UP and DOWN repeat while held,
after 2 s with `KEY_FAST`; the release that ends a repeat is not reported again.

## Message terminal

- Open with UP on the main screen, leave with OK. The process half keeps running (thermostats, relay, counter): the machine works
- Everything printed with `printk()` is kept in a RAM ring buffer (`CONFIG_PANEL_TERMINAL_BUFFER_SIZE`, 1024 bytes, power of two) from the very start;
  on opening the screen shows what is still in the buffer (from a line start), then new text as it arrives. The oldest text is overwritten
- `src/terminal.c` defines Zephyr's weak `arch_printk_char_out()`: no UART is needed; the buffer is written with interrupts locked, so `printk` works from any thread or ISR
- Screen: the same page as the CAN frame viewer (title and hint 18 pt, scroll area `console8pt`, 40 columns, 39 lines); `\n` starts a new line, long lines wrap, `\r` is ignored, `\t` is a space
- Printed at start-up, one line each, 40 columns (label of 8 characters, then the value); after that every CAN controller state change
  (`OK`, `warning`, `error-passive`, `bus-off`, error counters, `x2` = changed twice since the last line); `NVS` only when mounting fails:

```
Zephyr  RTOS 4.5.99
MCU     STM32F072XB, 48 MHz, 128 KB
UID     002A0018 5943570E 20363638
CAN     500 kbit/s, node-ID 0x01
Display R61581 (detected)
CAN     error-passive TX 0 RX 255 x2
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

- Settings screens (die and punch thresholds, relay delay, product counter reset) and saving settings to NVS (the product counter is not saved)
- Node address change at run time: `panel_apply_node_id()` recomputes the ids, but the CAN filters are installed at start-up and would have to be re-added
- Race on the relay `stat` between the `k_timer` (ISR) and the main loop (same as before between TIM7 and `main`)
- Optional: draw a whole text line in one window to speed the display up further (estimated, not measured)

## Known notes

- `tft_widgets.h` lines 127–128 and 215–216: the initial temperature text is `0x30` ("0"), a space (`0x20`) was agreed instead
- `console18pt` (menus, titles, hints): ASCII, Cyrillic and Є Ї є ї rendered from DejaVu Sans Mono Bold 22 px, monochrome, centred in the 16×24 cell, baseline unchanged (row 18); caps 16 rows, x-height 12. Icons, arrows (0x97 down arrow added) and box drawing are the original glyphs
- `console8pt` (CAN frame viewer): digits, Latin and Cyrillic capitals redrawn 5×9 on rows 0..8, all glyphs centred in the 8×11 cell (column 0 is the gap); box-drawing 0xB0..0xBB unchanged
- `number32pt` now has the glyphs `-`, `C`, `A`, `n` at codes 0x40..0x43 (after the icons 0x3A..0x3F), so `---` and `CAn` are visible
