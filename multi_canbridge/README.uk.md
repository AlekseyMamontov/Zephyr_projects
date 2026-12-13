# MULTI CANBRIDGE — триканальний CAN-міст з Wi-Fi

*[English version](README.md)*

MULTI CANBRIDGE (`multi_canbridge`) — плата з **трьома незалежними CAN-мостами** та **вузлом керування
через Wi-Fi**. Кожен міст встає в розрив CAN-шини автомобіля й пересилає трафік між двома
сторонами без втрати кадрів. Згодом він зможе також фільтрувати й підміняти кадри за
таблицями, які завантажуються на льоту. ESP32-S3 керує мостами, показує їхній трафік на
вебсторінці та передає його в програми на ПК через Wi-Fi.

Прошивка побудована на [Zephyr RTOS](https://zephyrproject.org/). Гарячий шлях моста працює
безпосередньо на регістрах FDCAN мікроконтролера STM32.

![MULTI CANBRIDGE](docs/board.webp)

> **Статус: у розробці.** Внутрішня шина, команди та вебсторінка перевірені на залізі.
> Пересилання моста під навантаженням, GVRET і USB/IP збираються та проходять тести на ПК,
> перевірка на стенді триває зараз. Див. [STATUS.md](STATUS.md).

## Можливості

- **3 CAN-мости** (STM32G473, classic CAN, 500 кбіт/с). Кожен міст має два зовнішні канали, A і B.
  - Шлях пересилання на регістрах бере кадр із RX FIFO і пише його прямо в TX FIFO іншого каналу. Коли черга передавання заповнена, кадр чекає (зворотний тиск) і не губиться.
  - 11- та 29-бітні ID, RTR-кадри й DLC 0 проходять без змін.
  - Після ввімкнення живлення мости працюють. Кожен напрямок (A→B, B→A) можна вимкнути командою.
  - Міст сам відновлюється після bus-off.
  - Рушій підміни влаштований як подвійний буфер з атомарною заміною вказівника. Порожня таблиця означає прозорий міст.
- **Внутрішня шина керування** (classic CAN, 1 Мбіт/с) між ESP32 і трьома STM32:
  - команди та відповіді мають найвищий пріоритет на шині;
  - вузли мовчать, доки їх не запитають;
  - один канал за раз можна **дзеркалити** на шину 1:1, тож 11- та 29-бітні кадри передаються без втрат.
- **Вузол Wi-Fi на ESP32-S3:**
  - вебсторінка англійською та українською: міст увімк/вимк, напрямки, дзеркало, стан вузлів і журнал кадрів;
  - сервер **GVRET** (TCP 23) для [SavvyCAN](https://github.com/collin80/SavvyCAN);
  - сервер **USB/IP gs_usb** (TCP 3240). Linux бачить плату як адаптер candleLight/gs_usb, і драйвер ядра `gs_usb` створює `can0` через Wi-Fi.

## Залізо

| Частина | Роль | CAN |
|---|---|---|
| MCU1 — STM32G473 | міст 1 | внутрішня: FDCAN1 (PB8/PB9) · A: FDCAN2 (PB12/PB13) · B: FDCAN3 (PA8/PA15) |
| MCU2 — STM32G473 | міст 2 | внутрішня: FDCAN2 (PB5/PB6) · зовнішні: FDCAN1 + FDCAN3 |
| MCU3 — STM32G473 | міст 3 | внутрішня: FDCAN2 (PB5/PB6) · зовнішні: FDCAN1 + FDCAN3 · SPI до ESP32 |
| ESP32-S3-N8R2 | керування, Wi-Fi | внутрішня шина через TWAI (RX io47 / TX io48) |

Інше:
- Кожен STM32 має власний кварц 16 МГц: ядро працює на 160 МГц, FDCAN на 80 МГц.
- Кожен зовнішній канал має власний трансивер і перемичку 120 Ω (`CANx_120`).
- Внутрішня шина термінована на платі з обох кінців і виведена на роз'єм *Internal CAN_H / CAN_L*.

## Як це працює

```
 шина авто A ──┐                      ┌── шина авто B
               │     MCU1 (міст)      │
               └── FDCAN2 ⇄ FDCAN3 ───┘        (MCU2, MCU3: так само)
                        │ FDCAN1
 ═════════════ внутрішня CAN-шина, 1 Мбіт/с ═════════════
                        │ TWAI
                    ESP32-S3 ── Wi-Fi ──  вебсторінка · SavvyCAN (GVRET) · Linux can0 (USB/IP)
```

### Протокол внутрішньої шини

Повний опис — у [`common/include/multi_canbridge_protocol.h`](common/include/multi_canbridge_protocol.h).
Зарезервовано лише п'ять ідентифікаторів. Усе інше на внутрішній шині — трафік дзеркала.

| ID | Від кого | Зміст |
|---|---|---|
| стандартний `0x000` | ESP32 | команда: `[код][маска вузлів][аргументи]` |
| розширений `0x00000000` | — | лишається вільним, щоб кадри дзеркала не обганяли відповіді |
| розширений `0x00000001..3` | MCU1..3 | відповідь: `[код][результат][прапорці][fw][переслано A][переслано B]` |
| будь-який інший | вузол, що дзеркалить | зовнішній кадр, скопійований 1:1 |

Стандартний `0x000` виграє арбітраж у будь-якого іншого кадру. У розширених відповідей базовий
ID дорівнює 0, тому вони виграють у всіх інших стандартних і розширених ID. Через це дзеркало
ніколи не затримує ні команду, ні відповідь.

Якщо зовнішній кадр має один із зарезервованих ID, вузол кодує його на своєму ID відповіді
з мітками `E0`/`E8`.

## Структура репозиторію

```
multi_canbridge/
├── boards/canmodule/multi_canbridge/  опис плати для Zephyr (3 × STM32G473 + ESP32-S3)
├── common/include/multi_canbridge_protocol.h  протокол внутрішньої шини, спільний для обох сторін
├── stm32/                              прошивка мостів (одне джерело, три варіанти плати)
├── esp32_web/                          ESP32-S3: точка доступу Wi-Fi, вебсторінка, GVRET, USB/IP gs_usb
├── tools/bridge_test.sh                автоматична перевірка моста з ПК на Linux (can-utils)
├── docs/                               нотатки щодо GVRET, послідовність тестів (PDF), фото плати
├── CONCEPT.md                          рішення та плани (російською)
└── STATUS.md                           поточний стан і план тестів (російською)
```

## Збирання

Потрібні Zephyr 4.5 або новіший і Zephyr SDK. Копіювати плату в дерево Zephyr не треба:
кожен застосунок сам додає `boards/` до `BOARD_ROOT` у своєму `CMakeLists.txt`.

З кореня west-workspace:

```bash
# три вузли-мости (номер вузла береться з варіанта плати)
west build -p -b multi_canbridge/stm32g473xx/mcu1 multi_canbridge/stm32 -d build/mcu1
west build -p -b multi_canbridge/stm32g473xx/mcu2 multi_canbridge/stm32 -d build/mcu2
west build -p -b multi_canbridge/stm32g473xx/mcu3 multi_canbridge/stm32 -d build/mcu3

# ESP32-S3
west build -p -b multi_canbridge/esp32s3/procpu multi_canbridge/esp32_web -d build/esp32_web
```

Прошивання:
- **STM32:** `west flash -d build/mcu1` (ST-Link) або записати `build/mcuN/zephyr/zephyr.bin` за адресою `0x08000000` через STM32CubeProgrammer.
- **ESP32-S3:** `west flash -d build/esp32_web --esp-device /dev/ttyACM0`.

## Швидкий старт

1. Увімкни плату й під'єднайся до Wi-Fi **`MULTI_CANBRIDGE`** (пароль `multicanbridge`).
2. Відкрий **http://192.168.4.1/**. Кнопка *Ping all* покаже всі три вузли.
3. Під'єднай програми на ПК:
   - **SavvyCAN:** *Connection → Add new device → Network (GVRET)* → `192.168.4.1`, потім натисни кнопку **GVRET** на вебсторінці. Номери шин 0–5 — це MCU1-A … MCU3-B, шина 6 — внутрішня.
   - **SocketCAN у Linux** через USB/IP. Це один канал listen-only, у ньому йде трафік дзеркала:
     ```bash
     sudo modprobe vhci-hcd
     sudo usbip attach -r 192.168.4.1 -b 1-1
     sudo ip link set can0 type can bitrate 500000 listen-only on
     sudo ip link set can0 up && candump can0
     ```
4. Що дивитися, обирай кнопками **Mirror A / Mirror B** потрібного вузла.

## Перевірка

Під'єднай два канали адаптера до каналів A і B одного моста й запусти:

```bash
./tools/bridge_test.sh -a can2 -b can3                        # окремі кадри + потік 20000 кадрів
./tools/bridge_test.sh -a can2 -b can3 -i can1 --interactive  # + увімк/вимк моста та дзеркало
```

Повна послідовність перевірки на стенді — у [docs/MULTI_CANBRIDGE_TESTS.pdf](docs/MULTI_CANBRIDGE_TESTS.pdf).

## Плани

- Таблиці фільтрів і підміни на льоту: монопольне завантаження внутрішньою шиною з CRC і тайм-аутом, зберігання у flash.
- Команди вузлам для швидкості зовнішнього каналу та для надсилання кадрів. З ними плата зможе надсилати кадри із SavvyCAN і з `cansend can0`.
- Багатоканальний gs_usb (`can0`…`can6`), CANBlaster для CANgaroo і RealDash для приладових панелей.
- Справжній USB ESP32-S3 як пристрій gs_usb, для Android і RealDash.

## Пов'язані проєкти

- [CANnectivity](https://github.com/CANnectivity/cannectivity): відкрита прошивка gs_usb для Zephyr.
- [USBCANFD_for_CANnectivity](https://github.com/AlekseyMamontov/USBCANFD_for_CANnectivity): адаптери CAN FD / LIN того ж автора.
- Описи плат у Zephyr: [boards/canmodule](https://github.com/zephyrproject-rtos/zephyr/tree/main/boards/canmodule).
- [can-module.com](http://can-module.com/)

## Ліцензія

[Apache License 2.0](LICENSE). Кожен вихідний файл має позначку `SPDX-License-Identifier: Apache-2.0`.

## Автор

Олексій Мамонтов — [github.com/AlekseyMamontov](https://github.com/AlekseyMamontov)
