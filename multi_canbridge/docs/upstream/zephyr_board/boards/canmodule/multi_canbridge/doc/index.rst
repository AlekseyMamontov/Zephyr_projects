.. zephyr:board:: multi_canbridge

Overview
********

The MULTI CANBRIDGE is a six-channel CAN bridge board built from three STM32G473
microcontrollers and one ESP32-S3-N8R2 module. Each STM32G473 drives two external
CAN channels, the ESP32-S3 provides Wi-Fi and Bluetooth LE. All four chips share a
classic CAN internal bus. More information can be found on the `can-module.com website`_.

Every chip is a separate Zephyr target:

======================================  =====================================================
Target                                  Role
======================================  =====================================================
``multi_canbridge/stm32g473xx/mcu1``     two external CAN channels, internal bus, USB
``multi_canbridge/stm32g473xx/mcu2``     two external CAN channels, internal bus
``multi_canbridge/stm32g473xx/mcu3``     two external CAN channels, internal bus, SPI to ESP32-S3
``multi_canbridge/esp32s3/procpu``       internal bus (TWAI), SPI to MCU3, Wi-Fi, Bluetooth LE
======================================  =====================================================

Hardware
********

- three STM32G473CB (Arm Cortex-M4F, 160 MHz, 128 KB flash, 128 KB SRAM), each with
  its own 16 MHz crystal, SWD header and status LED
- ESP32-S3-N8R2 module (8 MB flash, 2 MB PSRAM)
- six external CAN channels, each with a 120 Ohm termination jumper
- internal CAN bus between the four chips, with a pin header to connect an external tool
- USB Type-C connected to the ESP32-S3 native USB-Serial/JTAG
- USB pin header connected to MCU1

Default Zephyr Peripheral Mapping
=================================

MCU1
----

.. rst-class:: rst-columns

- Internal CAN_RX (FDCAN1) : PB8
- Internal CAN_TX (FDCAN1) : PB9
- CAN_RX A (FDCAN2) : PB12
- CAN_TX A (FDCAN2) : PB13
- CAN_RX B (FDCAN3) : PA8
- CAN_TX B (FDCAN3) : PA15
- USB_DN : PA11
- USB_DP : PA12
- ledSTAT : PA3
- SWDIO : PA13
- SWCLK : PA14
- NRST : PG10

MCU2 and MCU3
-------------

.. rst-class:: rst-columns

- CAN_RX A (FDCAN1) : PA11
- CAN_TX A (FDCAN1) : PA12
- CAN_RX B (FDCAN3) : PA8
- CAN_TX B (FDCAN3) : PA15
- Internal CAN_RX (FDCAN2) : PB5
- Internal CAN_TX (FDCAN2) : PB6
- ledSTAT : PA3
- SWDIO : PA13
- SWCLK : PA14
- NRST : PG10

MCU3 only, SPI1 towards the ESP32-S3:

.. rst-class:: rst-columns

- SPI_NSS : PA4
- SPI_SCK : PA5
- SPI_MISO : PA6
- SPI_MOSI : PA7

ESP32-S3
--------

.. rst-class:: rst-columns

- Internal CAN_RX (TWAI) : IO47
- Internal CAN_TX (TWAI) : IO48
- SPI_CS : IO14
- SPI_SCK : IO12
- SPI_MISO : IO13
- SPI_MOSI : IO11
- UART0_TX : IO43
- UART0_RX : IO44
- USB_DN : IO19
- USB_DP : IO20
- LED : IO1

The internal bus carries classic CAN frames only, because the ESP32-S3 TWAI
controller does not support CAN FD.

Supported Features
==================

.. zephyr:board-supported-hw::

System Clock
============

On each STM32G473 the system clock is 160 MHz from the PLL driven by the 16 MHz
crystal. The FDCAN1, FDCAN2 and FDCAN3 peripherals are driven by PLLQ at 80 MHz.

Programming and Debugging
*************************

.. zephyr:board-supported-runners::

Build and flash applications as usual (see :ref:`build_an_application` and :ref:`application_run`
for more details).

STM32G473
=========

Each STM32G473 has its own SWD header and is flashed with an ST-LINK debugger. When
several ST-LINK probes are connected, select one with ``--dev-id``.

Here is an example for the :zephyr:code-sample:`blinky` application on MCU1.

.. zephyr-app-commands::
   :zephyr-app: samples/basic/blinky
   :board: multi_canbridge/stm32g473xx/mcu1
   :goals: flash

ESP32-S3
========

The ESP32-S3 is flashed through the USB Type-C port. Applications are built with
MCUboot through sysbuild.

.. zephyr-app-commands::
   :zephyr-app: samples/hello_world
   :board: multi_canbridge/esp32s3/procpu
   :goals: flash

References
**********

.. _can-module.com website:
   https://can-module.com

.. _STM32G473 on www.st.com:
   https://www.st.com/en/microcontrollers-microprocessors/stm32g473cb.html

.. _ESP32-S3 on www.espressif.com:
   https://www.espressif.com/en/products/socs/esp32-s3
