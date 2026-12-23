# UI design ideas (working notes, not part of README)

Notes from the discussion of 2026-12-19. Nothing here is implemented yet.

## Rules that keep the screen fast

1. **Only "fast" colours** — RGB565 values whose high byte equals the low byte: one bus write and four WR strobes
   per pixel (`tft_write_char_fast`, `tft_fast_fill_window`). 256 such colours exist; a usable palette:

   | Colour | RGB565 | Role |
   |---|---|---|
   | black | `0x0000` | background |
   | white | `0xFFFF` | main text |
   | grey | `0x4A4A` | frames, inactive |
   | light grey | `0xB5B5` | captions |
   | red-orange | `0xE0E0` | heater on, alarm |
   | yellow | `0xE7E7` | warning, "heating up" |
   | green | `0x0707` | normal, "in tolerance" |
   | cyan | `0x1F1F` | accent, selected item |

2. **Dark theme**: black background, colour only for states; clearing is the fastest fill.
3. **Redraw only what changed**: dynamic widgets already do it; next step — redraw only the changed digits.
4. **Icons as 1-bit font glyphs**, not RGB565 sprites: 32×32 = 128 bytes, any palette colour (as the 230V and
   button icons of `number32pt`).
5. **Bars drawn by increment**: fill only the part between the old and the new value.

Cheap effects: alarm blink by changing one widget's colour every 0.5 s; heater flame animation from 2–3 glyphs;
smooth relay-cycle bar (relay tick is 100 ms now).

## Main screen layouts (320×480 portrait)

### Variant 1 (A) — "two cards", temperatures first
```
┌──────────────────────────┐
│ Тарілка D200   ● CAN  ⚡ │  status: program, link, 230V
├────────────┬─────────────┤
│  МАТРИЦЯ   │  ПУАНСОН    │
│   2 0 3    │   1 9 8     │  32pt
│ ▓▓▓▓▓▓▓░░  │ ▓▓▓▓▓▓░░░   │  bar up to the set point
│ 200/205 🔥 │ 200/205 🔥  │  set points + heater
├────────────┴─────────────┤
│ Лічильник       1 2 4 5  │  32pt
│ Циліндр  ▼ опущено       │
├──────────────────────────┤
│ OK Меню  ↑Term ↓can      │
└──────────────────────────┘
```
Temperature digits coloured by state: yellow below the set point, green in tolerance, red above / break.

### Variant 2 (B) — "counter in the centre"  ← CHOSEN by the author (2026-12-19)
```
┌──────────────────────────┐
│ D200   M 203°   П 198°   │  temperatures small, coloured by state
├──────────────────────────┤
│                          │
│        1 2 4 5           │  big counter
│        виробів           │
│                          │
├──────────────────────────┤
│ ▓▓▓▓▓▓▓▓▓░░  реле 3.5 с  │  relay cycle countdown bar
├──────────────────────────┤
│ OK Меню  ↑Term ↓can      │
└──────────────────────────┘
```

### Variant 3 (C) — "cycle as a process", for the future automatic machine (operations and transitions)
```
┌──────────────────────────┐
│ D200        ● CAN   ⚡   │
│ M 203°  ✓   П 198°  ✓    │
├──────────────────────────┤
│ ✓ 1. Нагрів              │
│ ▶ 2. Притиск     2.1 с   │  current step highlighted
│ · 3. Підйом              │
├──────────────────────────┤
│ Лічильник 1245           │
│ OK Меню  ↑Term ↓can      │
└──────────────────────────┘
```

## Idea: screen / application profile chosen in the menu

The menu chooses the main-screen layout and with it the application, so the same panel serves other machines:
the semi-automatic press (variant 2), a greenhouse, etc.

Example "greenhouse" with MAX31855 thermocouple converters on the remote nodes:
- MAX31855 gives a **signed** 14-bit temperature, 0.25 °C per step, −270..+1800 °C (MAX6675: unsigned, 0.25 °C, 0..1023 °C).
- So the CAN temperature field needs, besides ID + start bit + length: **signed yes/no** and a **scale**
  (°C per step: 1 for the PLC frame, 0.25 for raw MAX31855 data).
- Display: a minus sign and 4 characters (`-12`, `-270`, `1023`): the 3-digit 32pt field and `TEMP_MAX 999`
  (above = "---" break) must change; the break code must not be confused with a valid negative value
  (MAX31855 reports faults in separate bits — the remote node should send a dedicated fault value).
- Thermostat mode for a greenhouse: cooling/heating, hysteresis around one set point, maybe several zones.

## Effects discussed on 2026-12-19 (after the LVGL video)

- **Screen change by hardware scroll**: the whole screen is the scroll area (33h), the start (37h) moves by one
  text row (24 px) per step; the GRAM wraps, so the rows that appear at the bottom are GRAM rows 0..k-1 — draw the
  next row of the new screen there just before it shows. 20 steps ≈ 0.3 s. Big widgets (32pt) drawn at the end.
- **Odometer on the counter**: changed digits roll up in their own window over ~5 frames. The digits of
  `number32pt` lie in flash one after another like a tape, so a frame is just the glyph pointer moved by a few
  rows; only 9→0 needs two pieces (after '9' comes the 230V icon 0x3A, not '0').
- **Gradient**: only as a separate output function "text on a gradient" (background colour chosen by the row),
  for headers; the fast output on a plain background stays as it is. Fast blue steps: 0x0000, 0x0808, 0x1010, 0x1818.
  To be tried on one screen first (e.g. the menu header).
- **Circular gauge (arc)** as in the LVGL "meter" video (240×240, ~270° arcs, ticks and labels 0..100):
  - static part (circle, ticks, labels) drawn once; the arc lives on its own ring that overlaps nothing, so erasing
    is a fill with the background colour — nothing is read back from the display;
  - only the difference is drawn (value 40→45: paint sector 40..45; down: fill it with background);
  - geometry precomputed by a script at build time: for every angle step the ring's horizontal spans
    (row, x_start, x_end) in a flash table (~8–10 KB for r ≈ 100 px, 12 px thick, 1° steps); no trigonometry on the M0;
  - gradient along the arc is free (each angle step has its own fast colour); edges are not anti-aliased (1 px steps).
  - Idea for variant 2: **relay-cycle ring around the big counter** — fills during the relay delay (yellow → green),
    resets when the cylinder goes up, then the odometer adds +1.
- Not worth it: real transparency, shadows, blur, fades — they need the background pixels (no frame buffer,
  reading the display over the 8-bit bus is slow).

## Work plan (UI)

1. NVS and SDO (next).
2. Main screen variant 2.
3. **Circular (arc) indicator** — flash table of ring spans, incremental drawing (see above); first use: relay-cycle ring around the counter.
4. Odometer on the counter. In `number32pt` put '0' right after '9' again and move the icons (230V etc.) to the
   end of the table, so every digit change is a pure pointer shift along the "tape" (icon codes in the code change with it).
5. Gradient header (separate output function), tried on one screen.
6. Screen change by hardware scroll.
7. Profiles / other applications (greenhouse with MAX31855, motorhome information display) — see below.

## Idea: the panel as a base for other displays (motorhome etc.)

Goal: with minimal changes a person turns the panel into an information display with many readings.
Thoughts: keep one shared core (TFT driver, fonts, widgets, settings engine, terminal, CAN, NVS/SDO) and make
each application a thin layer: its screens plus a table of CAN signals (ID, start bit, length, signed, scale,
unit, limits) bound to widgets (number, bar, arc). Possibly a separate project name for the motorhome version.
