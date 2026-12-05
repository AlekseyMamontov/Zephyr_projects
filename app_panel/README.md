# CAN_TFT panel — Zephyr port (STM32F072)

<img src="boards/canmodule/can_tft_panel/doc/img/photo_tft_panel_white.webp" alt="CAN_TFT_panel" width="600">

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
- **Program menu** (plate presets) and a settings menu (settings screens and NVS storage are still to do, see TODO)
- **CAN frame viewer** (press DOWN on the main screen): one line per frame, `ID:02B D:8 7E 2F 5D 1E 50 BB E0 73`,
  standard (3 digits) and extended (8 digits) IDs, hardware vertical scrolling, received (`N`) and lost (`L`) counters
- **Link indicator**: while the CAN controller is error-passive or bus-off the bottom line shows `no can connect`
- Node address and CAN bit rate are read from a 74HC165 shift register at start-up

## Hardware

| Part | Notes |
|---|---|
| MCU | STM32F072CB (128 KB flash, 16 KB RAM), HSE 8 MHz → PLL → 48 MHz |
| CAN | bxCAN on PB8 / PB9 |
| Display | 3.5" TFT, 8-bit parallel (data on `GPIOA->ODR` low byte, control lines on GPIOB), R61581-class controller |
| Keys | 3 buttons on PB0–PB2 (`gpio-keys`) |
| Address / speed | 74HC165 shift register |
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

Measured size with `speed.conf`: Flash 68 392 B (53.9% of the 124 KB code partition), RAM 8 672 B (52.9% of 16 KB).

## Project layout

| Path | Purpose |
|---|---|
| `src/main.c` | Zephyr glue: `panel_early_init` (GPIO, node address and speed from the 74HC165), CAN (bit rate, filters from `Stanok`, receive callback `rx_cb` into a 128-frame `k_msgq`), IWDG, NVS, `k_timer` 500 ms (relay, was TIM7) and 5 ms (keys, was TIM14), then `panel_main()` (interface thread; the process thread `hw` is started from it, see Threads) |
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
- Check on hardware: TFT GPIO (`panel_early_init`), key polling (`k_timer` 5 ms), node address and CAN speed from the 74HC165
- Race on the relay `stat` between the `k_timer` (ISR) and the main loop (same as before between TIM7 and `main`)
- Optional: draw a whole text line in one window to speed the display up further (estimated, not measured)

## Known notes

- `tft_widgets.h` lines 127–128 and 215–216: the initial temperature text is `0x30` ("0"), a space (`0x20`) was agreed instead
- `tft_panel_8bit.h`, `widget_print_temp`: `'-'` instead of `0x20` (the screen looks empty anyway because of the `number32pt` font)
