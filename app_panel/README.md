# CAN_TFT panel — порт на Zephyr (STM32F072)

Zephyr 4.5.99-dev (main на 27.11.2026), плата `can_tft_panel` (на основе вашей `usbcan_iso`), toolchain gnuarmemb (arm-none-eabi-gcc 13.2).

## Сборка
    west build -b can_tft_panel app_panel
Плата лежит в `app_panel/boards/canmodule/can_tft_panel/` и находится автоматически (отдельный BOARD_ROOT не нужен).
В dts: HSE 8 МГц -> PLL 48 МГц, CAN PB8/PB9, IWDG, 3 кнопки (gpio-keys, PB0-2), пины TFT и 74HC165 (узел `zephyr,user`),
раздел кода 124 КБ и раздел `storage_partition` 4 КБ под NVS.

## Структура
- `src/main.c`  — обвязка Zephyr: panel_early_init (GPIO, адрес узла и скорость из 74HC165), CAN (бит-рейт, фильтры из `Stanok` -> `k_msgq` на 32 кадра),
                  IWDG (кормится из главного цикла), NVS, k_timer 500 мс (реле, был TIM7) и 5 мс (кнопки, был TIM14), затем `panel_main()`
- `src/panel.c` — ваш `main.c`, сгенерированный скриптом `tools/port_main.py` (повторить после изменений: `python3 tools/port_main.py <ваш main.c> src/panel.c`)
- `src/ui/*.h`  — ваши заголовки; изменено: `MAX_BUFFER_CAN` 128 -> 2 (кольцо заменено k_msgq) и пауза дисплея `k_msleep()` в `init_tft_display`
  (файлы `tft_panel_8bit.h`, `tft_widgets.h`, `tft_screens.h` — версии от 29.11.2026; остальные заголовки — прежние)

## Что заменено в коде панели
RCC/FLASH/CAN на регистрах и обработчик CEC_CAN (NMT теперь обрабатывается при чтении очереди), SysTick (`tft_pause_ms`), `CAN_transmit` (теперь `can_send`),
таймеры TIM7/TIM14 (теперь k_timer). Остальной код не менялся.

## Результат сборки (плата can_tft_panel, файлы от 29.11.2026)
Flash 57 304 Б (45% от раздела кода 124 КБ), RAM 6 632 Б (40,5% из 16 КБ). На `stm32f072b_disco` с версией от 28.11 было 56 456 / 6 512 Б.

## Добавлено по ходу
- нижняя строка Screen1: пока CAN недоступен (error passive / bus-off по `CAN->ESR`), вместо подсказок кнопок выводится `no can connect`
  (виджет `w_widget_nocan`, функция `link_indicator_update()` в `main.c`)
- `CAN_transmit`: `can_send` с колбэком, иначе без шины главный цикл блокируется и IWDG перезагружает модуль

## Не сделано (TODO)
- сохранение настроек в NVS (NVS смонтирован, чтение/запись не подключены)
- проверить на железе: GPIO TFT (panel_early_init), опрос кнопок (k_timer 5 мс), адрес узла и скорость CAN из 74HC165
- гонка за `stat` реле между k_timer (ISR) и главным циклом (как и раньше между TIM7 и main)
- не запускалось на железе; проверена только компиляция

## Не применено в ваших файлах (замечено при сравнении)
- `tft_widgets.h`, строки 127-128 и 215-216: начальный текст температуры `0x30` («0»), договорились про пробелы (`0x20`)
- `tft_panel_8bit.h`, `widget_print_temp`: `'-'` вместо `0x20` (на экране всё равно пусто из-за шрифта `number32pt`)
