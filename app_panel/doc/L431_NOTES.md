# STM32L431 on the panel board (working notes, not part of README)

Discussed on 2026-12-20. Nothing implemented yet. Plan: after NVS/SDO, build the same project for both chips
(`-b can_tft_panel` for the F072, a board variant for the L431).

## Chip

| | F072CB | L431 |
|---|---|---|
| Core | Cortex-M0, 48 MHz | Cortex-M4F, 80 MHz, FPU |
| RAM | 16 KB (≈12 used) | 64 KB |
| Flash | 128 KB | 128 KB (L431**CB**) / 256 KB (L431**CC**) — check the marking |
| CAN | bxCAN | bxCAN (same Zephyr driver) |

256 KB (CC) leaves room for two firmware slots + MCUboot: firmware update over CAN with rollback.

## LQFP48 pin compatibility (checked against DS9826 and DS11453)

Identical except:

| Pin | F072CB | L431 | Note |
|---|---|---|---|
| 5, 6 | PF0/PF1 (OSC) | PH0/PH1 (OSC) | same function |
| 8, 9 | VSSA, VDDA | VSSA/VREF−, VDDA/VREF+ | same |
| 36 | VDDIO2 | VDD | board ties it to 3.3 V |
| 44 | BOOT0 | PH3/BOOT0 | same |

Software differences:
- CAN on PB8/PB9: F072 AF4, L431 AF9 (pinctrl names in the board files only).
- L431: PB3 (JTDO), PB4 (NJTRST), PA15 (JTDI) are JTAG after reset; `panel_early_init` switches them to GPIO
  through MODER anyway (PB3 = display RD). SWD on PA13/PA14 unaffected.
- `panel_early_init`: F0 `PRFTBE` → L4 `PRFTEN`, `ICEN`, `DCEN` (under `#ifdef` of the series).
- Terminal MCU line: add L431 (DEV_ID 0x435); UID/flash-size addresses come from the CMSIS headers.

## Display bus timing (from the datasheets in the project chat)

R61581 (TRM rev 1.20, table 59, DBI type B; 8-bit, 16 bpp = "2 transfers"):
twc2 ≥ 40 ns, twrl2 ≥ 20 ns, twrh2 ≥ 20 ns, data setup twds ≥ 15 ns, data hold twdh ≥ 20 ns;
read: trdl ≥ 170 ns, trdh ≥ 250 ns, access ≤ 150 ns.

ILI9488 (DBI type B): twc ≥ 40 ns, twrl/twrh ≥ 15 ns, data setup/hold ≥ 10 ns; ID read trdl ≥ 45 ns, access ≤ 40 ns.

- F072 at 48 MHz (≈21 ns per cycle): margins come by themselves — works without delays.
- L431 at 80 MHz (12.5 ns per cycle): a GPIO write is 1–2 cycles, so WR low/high and the data hold after WR high
  can fall below 20 ns → 1–2 NOP per edge, tuned on hardware:

```c
#if defined(CONFIG_SOC_SERIES_STM32F0X)
#define TFT_WR_PAUSE()                              /* 48 MHz: a GPIO write is already ~40 ns */
#else
#define TFT_WR_PAUSE()  __NOP(); __NOP()            /* 80 MHz: R61581 needs >= 20 ns per WR half */
#endif
```
- Controller ID read (auto-detect) uses 1 µs pauses: fine on both.

## Expected gain (estimates, to be measured — e.g. a "Fill 320x480: N ms" line in the terminal)

- Fills / plain background (display-bound): ≈160 ns → ≈100–120 ns per pixel, full screen ≈25 ms → ≈15–18 ms (×1.3–1.6).
- Text and glyphs (CPU-bound on the M0): ×2–2.5.
- Logic and calculations (CAN parsing, scaling of signals, arcs): ×3–5, more with the FPU.
