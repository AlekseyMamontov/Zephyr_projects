# boards — определение платы multi_canbridge (vendor canmodule)

Полный, самодостаточный комплект платы с уже **исправленным MCU1**
(`can-internal=&fdcan1`, `can-ext-a=&fdcan2`, `can-ext-b=&fdcan3`).

## Как плата находится при сборке

Копировать плату в дерево Zephyr не нужно: `stm32/CMakeLists.txt` и
`esp32_web/CMakeLists.txt` сами добавляют эту папку в `BOARD_ROOT`.
Если плата `multi_canbridge` лежит ещё и в `zephyr/boards/canmodule/`, сборка
остановится с ошибкой «defined multiple», поэтому оттуда её надо убрать.
Когда плата попадёт в Zephyr, строку с `BOARD_ROOT` из обоих CMakeLists.txt удалим.

Доступные цели:

    multi_canbridge/stm32g473xx/mcu1
    multi_canbridge/stm32g473xx/mcu2
    multi_canbridge/stm32g473xx/mcu3
    multi_canbridge/esp32s3/procpu

## Состав

    canmodule/multi_canbridge/
    ├── board.yml, board.cmake, Kconfig*          общее
    ├── multi_canbridge_g473_common.dtsi          общая часть трёх STM32G473
    ├── multi_canbridge_g473_mcu23.dtsi           общая часть MCU2/MCU3
    ├── multi_canbridge_stm32g473xx_mcu{1,2,3}.*  три варианта STM32
    ├── multi_canbridge_esp32s3_procpu.*          ESP32-S3
    ├── multi_canbridge_esp32s3-pinctrl.dtsi
    ├── support/openocd.cfg                       прошивка STM32 по ST-Link
    └── doc/index.rst
