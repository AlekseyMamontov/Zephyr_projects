/* slot_panel.h - machine programs (slots) built into the firmware.
 *
 * Slots 0..5 are the plates of the program menu, slot 6 is "Налаштований" (edited on the panel).
 * These are the defaults: the values in use are kept in RAM (slot_settings[] in panel.c), saved to flash (NVS)
 * by "Зберегти та вийти", and later changeable over SDO (objects 0x2000 + slot). The plate names are shown by the
 * menu widgets in ui/tft_widgets.h. Relay delay in steps of 100 ms. */
#ifndef SLOT_PANEL_H_
#define SLOT_PANEL_H_

#include <stdint.h>

struct plate_slot{
	int32_t matrix_on_temperature;     // °C
	int32_t matrix_off_temperature;
	int32_t punch_on_temperature;
	int32_t punch_off_temperature;
	int32_t relay_delay;               // in steps of 100 ms (relay k_timer 100 ms)
};

#define SLOT_PANEL_COUNT  6            // plates 0..5
#define SLOT_MANUAL       6            // "Налаштований"
#define SLOT_TOTAL        7

static const struct plate_slot slot_panel_default[SLOT_TOTAL]={
	/*  matrix on/off   punch on/off   relay delay */
	{   200, 205,       200, 205,      35 },   // 0  Тарілка D200      3.5 s
	{   200, 205,       200, 205,      40 },   // 1  Тарілка D275      4.0 s
	{   200, 205,       200, 205,      50 },   // 2  Тарілка D300      5.0 s
	{   200, 205,       200, 205,      75 },   // 3  Тарілка D370      7.5 s
	{   200, 205,       200, 205,      30 },   // 4  Тарілка R220|R144 3.0 s
	{   190, 200,       190, 200,      25 },   // 5  Тарілка 200x140   2.5 s
	{   200, 205,       200, 205,      35 },   // 6  Налаштований      3.5 s
};

#endif /* SLOT_PANEL_H_ */
