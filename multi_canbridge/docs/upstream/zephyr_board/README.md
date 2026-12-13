# Zephyr PR: board multi_canbridge

Board only, no application code.

Contents:
- `0001-boards-canmodule-add-multi_canbridge.patch` - the commit for Zephyr
- `boards/canmodule/multi_canbridge/` - the same files, for reading and for the GitHub web UI

Checked on Zephyr 4.5.0 (41d10b59730):
- twister: hello_world, blinky and samples/drivers/can/counter build for all
  four targets without warnings (12 builds)
- check_compliance: Checkpatch, BoardYml, DevicetreeLinting, Gitlint, ImageSize,
  KconfigBasic, Nits, SphinxLint, TextEncoding, YAMLLint - all pass
- the MULTI CANBRIDGE application (stm32 and esp32_web) builds against these files

Before submitting, confirm on hardware:
- ESP32 LED is on IO1
- clocks and pins of all three STM32 and the ESP32-S3 (bench tests)

## PR title

    boards: canmodule: add multi_canbridge

## PR description

    Add the MULTI CANBRIDGE board: three STM32G473 MCUs and an ESP32-S3-N8R2
    module. Each STM32G473 drives two external CAN channels, all four chips
    share a classic CAN internal bus. The ESP32-S3 provides Wi-Fi and
    Bluetooth LE.

    Every chip is a separate target:
    - multi_canbridge/stm32g473xx/mcu1 (also USB)
    - multi_canbridge/stm32g473xx/mcu2
    - multi_canbridge/stm32g473xx/mcu3 (also SPI to the ESP32-S3)
    - multi_canbridge/esp32s3/procpu

    Tested on hardware: CAN on all three STM32 and the internal bus with the
    ESP32-S3 TWAI, LEDs, Wi-Fi.

Перевод описания:

    Добавлена плата MULTI CANBRIDGE: три микроконтроллера STM32G473 и модуль
    ESP32-S3-N8R2. Каждый STM32G473 обслуживает два внешних канала CAN, все
    четыре чипа соединены внутренней шиной classic CAN. ESP32-S3 даёт Wi-Fi и
    Bluetooth LE.

    Каждый чип - отдельная цель сборки:
    - multi_canbridge/stm32g473xx/mcu1 (ещё USB)
    - multi_canbridge/stm32g473xx/mcu2
    - multi_canbridge/stm32g473xx/mcu3 (ещё SPI к ESP32-S3)
    - multi_canbridge/esp32s3/procpu

    Проверено на железе: CAN на всех трёх STM32 и внутренняя шина с TWAI
    ESP32-S3, светодиоды, Wi-Fi.

The "Tested on hardware" line must match what the bench tests actually confirm.
