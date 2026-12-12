.. zephyr:board:: plc_can_module

Overview
********

CAN I/O module for a machine controlled by the CAN TFT panel: 6 optocoupler inputs, a mains (220 V) detector,
8 triac outputs and 2 MAX6675 thermocouple converters. STM32F072CB, isolated CAN (ISO1050).

Hardware
********

======================  ==========================================
CAN RX / TX             PB8 / PB9
Inputs 1..6             PA8, PA9, PA10, PA11, PA12, PA15 (active low)
Mains detector          PB2 (low while 220 V is present)
Outputs 0..7            PA0..PA7 (high = on)
MAX6675 SPI2            SCK PB13, MISO PB14, CS PB11 / PB12
74HC165 data, CLK, PL   PB4, PB3, PC13 (node address DIP switch)
LEDs STATUS, ERROR      PB0, PB1 (active low)
======================  ==========================================

Clocks: 8 MHz HSE -> PLL x6 = 48 MHz. Flash: 124 KB code + 4 KB storage (NVS).
