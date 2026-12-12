.. zephyr:board:: can_tft_panel

Overview
********

CAN TFT Panel: operator panel with an 8-bit (8080) TFT display, three buttons and a CAN bus
connection, based on the STM32F072CB. Board definition derived from ``usbcan_iso``.

Pinout
******

======================  ==========================================
Function                Pins
======================  ==========================================
CAN RX / TX             PB8 / PB9
TFT data D0..D7         PA0..PA7
TFT RD, WR, RS, CS, RST PB3, PB4, PB5, PB6, PB7
Buttons DOWN, OK, UP    PB0, PB1, PB2 (active low)
======================  ==========================================

PA8, PA9, PA10 are left as inputs: the schematic has a 74HC165 (U20) for the node address there,
but it is deliberately not fitted - the address and the bus speed are part of the settings instead.

Clocks: 8 MHz HSE -> PLL x6 = 48 MHz. Flash: 124 KB code + 4 KB storage (NVS).
