# Design notes: settings menu, slots, NVS, SDO (status: planning, nothing implemented yet)

## Current state
- Zephyr port builds and runs on hardware; viewer (view_can) done; all comments in English.
- Settings screens and NVS are not implemented. `Stanok` (struct Ram_to_Flash_block) is the working configuration;
  all bindings in main.c point to it. Defaults are in `defStanok`.

## Agreed ideas
- Slots: 7 = 6 plates (D200, D275, D300, D370, R220|R144, 200x140) + "Налаштований". `Stanok` stays the working copy,
  `Slots[7]` are loaded from NVS (defaults from `defStanok`). `slot_select(i)` = memcpy + clear runtime stat + `thermostat_init`.
- NVS: ids 1..7 = one blob per slot (about 208 B each, check with sizeof), id 0x10 = active slot. NVS has its own CRC and length,
  so only compare the length on read. Runtime flags (stat_*) and the product counter are NOT saved.
  The partition is 4 KB = two 2 KB pages, so about 2 KB usable: 7 slots fit but with little reserve.
- Slot names are fixed in firmware (no text input with 3 keys).
- Thermostat mode comes from the thresholds (`thermostat_init`): on < off = heating, on > off = cooling, on == off = disabled.
  So NO rule "on <= off" may be added. Allowed: a range per threshold, a warning for a small hysteresis, a mode indicator.
- Decided 2026-12-12: a disabled thermostat (on == off) switches its heater off (it used to keep the last state).
  Done in `Thermostat_processing`; `outputs_state_refresh()` then keeps sending OFF.

## Operator menu (proposal)
Program: slot choice. Settings: T-controller die, T-controller punch (on/off, step 1, hold = 5), relay delay (0.1 s),
product counter (reset), save and exit, exit. Optional: menu lock (hold OK 3 s), overheat/no-data timeout, "ready" indicator.

## SDO (CANopen) for installer settings
- Reference implementation: user's MOTOR_DC_2_pcs project (`SDO_object()`): expedited SDO only, 0x1000, 0x1008,
  0x1010 sub1 "save", 0x1011 sub1 "load", error codes in `error_msg[]`.
- Plan: table-driven object dictionary `{index, sub, size, ptr}` pointing into `Stanok`; size taken from the cmd bits
  (0x2F/0x2B/0x27/0x23); 16-byte CAN frames split into sub-indexes (id, dlc, TDLR, TDHR); 64-bit masks as two words.
  Proposed indexes: 0x2000 die, 0x2001 punch, 0x2002 relay, 0x2003 counter, 0x2004 cylinder, 0x2005 230 V, 0x2F00 active slot.
  0x1010 "save" writes `Slots[active]` to NVS. Own file `src/ui/sdo.h`.
- Bug in the motor project: case 0x2006 writes `can_id` instead of `can_speed`.
- Hybrid: operator edits temperatures and relay delay on the panel; IDs, masks and frames via SDO.

## Decisions (2026-12-04)
- Threads (later step, after slots/NVS/screens): control thread (rx, thermostats, relay, tx, SDO; higher priority) and UI thread
  (keys, menu, drawing; the only user of the TFT). Park the control thread with a semaphore at the top of its loop
  (not `k_thread_suspend`). IWDG must not depend only on the thread that gets parked.
- Common pair `hw_enter_config()` / `hw_leave_config()` replaces `view_off_pending` / `view_can_resume()`:
  enter = OFF to heaters and relay, park control loop; leave = clear THERMO_ON_OFF so thermostats resend ON by temperature,
  relay is NOT restored. Used by the viewer, the settings mode and NMT.
- NMT modes: Operational = work, SDO not served (abort 0x08000022 optional); Pre-operational = configuration mode,
  process stopped, SDO served; Stopped = only NMT.
- Entering configuration: from the "Налаштування" menu AND by NMT pre-operational over CAN. Leaving: NMT start / exit item.
- The data exchange screen (SDO traffic) opens on entering configuration by BOTH paths (menu item and NMT pre-operational over CAN),
  so the operator always sees the machine is not working.
- Auto-return: 20 minutes without SDO traffic -> back to Operational.
- Leaving configuration without `0x1010 "save"` keeps the changed values in RAM (confirmed): the installer can try the settings,
  test the machine, and save to NVS only if everything is fine. After a power cycle unsaved values are lost.
- Own SDO (table-driven, motor project style) is preferred over Zephyr CANopenNode (RAM/Flash cost, own PDO mask scheme, filter conflicts with the viewer).

## Single source (2026-12-04)
- The CubeIDE / bare-metal build is dropped. `src/panel.c` is the source and is edited directly; `tools/port_main.py`
  and the generation step are gone, and so are the weak stubs that kept the file compilable without Zephyr.
- `tools/scroll_test/` stays: it tests the display headers on the host, not the bare-metal build.

## Thread split (implemented 2026-12-04, not built or tested on hardware)
- `hw_step` (process: frames, thermostats, relay, PDO, `view_can_resume`) in thread `hw`, priority 5; `ui_step` in the main thread, priority 7.
- `panel_lock()` mutex: held by `hw` for each pass and by the UI during key handlers; drawing is outside the lock.
- Correction: `view_can_resume()` is KEPT. Clearing THERMO_ON_OFF alone would not switch a heater back on inside the on..off band,
  the explicit ON command after leaving the viewer is needed.
- IWDG fed by `panel_alive()` when both threads ran. Remaining known race: relay `stat` between the k_timer ISR and the threads.
- Built and flashed 2026-12-04: Flash 69 268 B (54.6%), RAM 10 200 B (62.3%) with speed.conf;ramfunc.conf.
- Verified on hardware: viewer throughput unchanged after the split, `cangen can0 -I 02B -L 8 -g 2 -n 1000 -p 10` -> N1000 L000.
- Verified on hardware: heaters come back on after leaving the viewer.
- Still to check on hardware: key response and redraw, relay delay, stack usage of `hw` and main.
- Warning cleanup (same day): widget pointer arrays made `struct tft_widget* const []` (152 B moved from RAM to flash),
  const chain on `screens`/`next`/`widgets`, unused locals removed, dead `tft_convert_data_to_char2` (snprintf) deleted,
  `window_oval` disabled with `#if 0`, `screen1_ERR_on` marked unused. Warnings 15 -> 0, flash unchanged.

## Hardware notes (2026-12-04)
- 74HC165 (U20) is on the schematic but deliberately NOT fitted: node address and CAN speed are settings
  (`Stanok.node_id`, `Stanok.can_speed`, set from the menu or over SDO). PA8/PA9/PA10 are left as inputs.
  Changing the address takes effect at restart: `panel_apply_node_id()` recomputes the ids, but the CAN filters
  are installed once at start-up in src/main.c.
- The board has a W25Q128 (16 MB) SPI NOR flash (U6) on SPI2 (PB12..PB15), chip select chosen by jumper J3
  (NSS / NSS_1 / NSS_2); SD card signals share the same bus. Not used yet. Options: move NVS (settings, slots,
  slot names) there via CONFIG_SPI_NOR, and/or keep a log (shift counters, faults). Fonts should stay in internal
  flash - reading glyphs over SPI would undo the drawing speed work.
- Open: which CS line J3 selects, whether the SD card is fitted, and whether the first step stays on the internal
  4 KB storage partition.

## Tech process / step sequencer (idea, 2026-12-05)
- The machine is a semi-automatic today (press button -> one cycle). The user wants the design to grow into an
  automatic machine described as operations with transitions (SFC-like).
- The user already has a proven model from their Linux machine (NanoPI-NEO-I2C project, Aleksey Mamontov):
  `Tech_process` (machine: list of operations, current operation/transition, command buffer, timer, thread)
  -> `Tech_operation` (one program = plate: thermostat block + on/off setpoints, counters, first/exit transition)
  -> `Tech_transition` (one step: type, info text, `check_sensors` (pins+values to wait for),
  `device_on_off` (pins+values to set), `transition_delay`, dependency chain, `move_to_next_transition` mask
  of what must complete, `temporary_counter`, `next_transition`, `alternative_next_transition`).
  Completion mask bits: PAUSE, PAUSE_TIMER_INIT, SENSORS_WAIT, DEVICE_ON_OFF, WAIT_DEPENDCY.
  The semi-automatic cycle there is 4 transitions, and `Stanok_All_operation[]` is 6 plates + semi-auto mode -
  exactly the seven entries of the panel's "Програма верстата" menu.
- Porting to the panel: keep the model and the notation; only the meaning of a "pin" changes. Outputs become CAN
  frames to send, inputs become id+mask+bit_offset on received frames (the panel already has both: `Data_can_msg`
  and the on/off `CAN_TxMailBox_TypeDef` pairs). Names like PNEVMOCYLINDR stay as indexes into a device table.
  `struct timespec` becomes 0.1 s units. POSIX timer/thread/signals are not needed: the `hw` thread and the
  existing k_timer already provide the loop and the tick. Transitions live in flash as `const`.
- Safety to add for an automatic machine: a fault (thermocouple, no CAN, step timeout) must stop the sequence and
  drive the outputs to a safe state; with a semi-automatic the operator is the safety.

## Build check and fixes (2026-12-11)
- Both projects are now built in the cloud session (Zephyr main 4.5.99, SDK 1.0.1) before delivery.
- `CONFIG_BOOT_BANNER=n`: the boot banner selected PRINTK (the long-standing Kconfig warning). Flash 69 312 -> 64 996 B.
- NMT parsing fixed to CiA 301 (byte 0 command, byte 1 node). The panel and the old PLC firmware had them swapped;
  the newer MOTOR_DC_2_pcs project already used the standard order. Nobody sends NMT on the machine yet.

## Panel <-> PLC (plc-can, node 3)
- Panel -> PLC 0x203: byte 0 output values, byte 1 mask. Die heater = output 0, punch heater = output 1, cylinder = output 2.
- PLC -> panel 0x183 inputs (bit 0 cylinder/counter, bit 1 button), 0x283 temperatures (die low 16 bits, punch high 16 bits).
- Done 2026-12-12: `outputs_state_refresh()` re-sends the three output states every second, `heartbeat_transmit()`
  sends 0x701 every second (also while the viewer is open). The PLC watches it (master node 1, 3 s, armed on the first heartbeat).
- Was the problem: outputs are commanded only on change. If the PLC resets (watchdog, brown-out during
  mains sags) its outputs come up off, but the panel still believes the heaters are on and never sends ON again.
  Options: re-send the wanted output state periodically (simplest, idempotent with the mask protocol), and/or react to the
  PLC boot-up frame (0x703, data 0x00) by re-sending. A periodic panel heartbeat would also let the PLC switch its
  outputs off when the panel is gone (CONFIG_PLC_MASTER_NODE_ADDRESS on the PLC).

## Temperature faults (2026-12-12)
- `---` = thermocouple open (PLC sends 0xFFFF), `CAn` = no frame for 3 s (TEMP_NO_DATA 0xFFFE, set by the panel).
  Both are above TEMP_MAX, so the thermostat fault path switches the heater off in both cases.
- `number32pt` layout: blank, '0'..'9', icons 0x3A..0x3F (230V, button off, button on, pim, pin, ERROR),
  then '-', 'C', 'A', 'n' at 0x40..0x43 (built from the digit segments). The driver maps 0x30..0x43 to glyphs 1..20.

## Open questions
1. What does "Напруга 230В" do (second indicator by frame, or does it send something)?
2. Is "Налаштований" the only editable slot, or are all seven editable?
3. Remember and load the active slot at start (id 0x10)?
4. Threshold ranges (proposal 20-400 C), small-hysteresis warning, mode indicator: which to take?
5. Which extras: menu lock, overheat/no-data protection, ready indicator, counter preset.
6. Full SDO or simplified (decided: standard CANopen, expedited is enough); also an .eds file?

## Next steps
1. Slots + NVS load/save (host test first). 2. Three simple operator screens. 3. SDO server. 4. Protection and indicators.
