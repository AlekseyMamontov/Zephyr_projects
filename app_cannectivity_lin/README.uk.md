# app_cannectivity_lin: CANnectivity + LIN

[English](README.md) | **Українська**

<img src="doc/img/usbcanfd_lin.webp" alt="Адаптер USBCANFD LIN" width="450">

Прошивка для адаптера **USBCANFD LIN**: один канал CAN FD і один канал LIN
на STM32G431CB, побудована на [Zephyr](https://zephyrproject.org) і
[CANnectivity](https://github.com/CANnectivity/cannectivity).
Та сама прошивка збирається і для плати **CANBRIDGE G473** (три канали CAN FD і один
канал LIN, див. [CANBRIDGE G473](#canbridge-g473)).

- **CAN FD** працює як стандартний пристрій gs_usb: Linux SocketCAN (`can0`), candle_api,
  CANgaroo та будь-які інші програми для gs_usb.
- **LIN** — другий USB-інтерфейс з протоколом lin_usb від
  [CANgaroo](https://github.com/Schildkroet/CANgaroo) (LindeApiDriver): commander
  (master) з таблицями розкладу, responder (slave), монітор шини, sleep і wakeup.
- LIN-контролер — драйвер Zephyr LIN API для USART STM32 (`st,stm32-lin`),
  запропонований до upstream Zephyr (див. [Upstream](#upstream)).

```
Складений USB-пристрій, VID:PID 1d50:606f
 ├─ IF0  gs_usb   (vendor, protocol 0xFF)  CAN FD   -> Linux gs_usb / candle_api
 ├─ IF1  lin_usb  (vendor, protocol 0x01)  LIN      -> CANgaroo LindeApiDriver
 └─      DFU runtime (з CANnectivity)
```

## Апаратна частина

| Функція | Пін |
| --- | --- |
| CAN RX / BOOT0, CAN TX | PB8, PB9 |
| Термінатор CAN (120 Ом) | PB5 |
| LIN TX, LIN RX (USART1, TJA1021) | PB6, PB7 |
| Підтяжка commander LIN (1 кОм) | PB4 |
| Світлодіоди CAN RX / TX, LIN RX / TX | PA6, PA5, PA3, PA4 |
| USB | PA11, PA12 |

LIN-трансивер завжди в нормальному режимі, його VBAT (12 В) береться з роз'єму LIN.
Без 12 В кадри LIN повідомляються з помилками.

### CANBRIDGE G473

Плата [`canbridge_g473`](https://docs.zephyrproject.org/latest/boards/canmodule/canbridge_g473/doc/index.html)
(STM32G473CB) вже є в Zephyr; LIN додається overlay-файлом застосунку
`app/boards/canbridge_g473_stm32g473xx.overlay`.

| Функція | Пін |
| --- | --- |
| CAN1, CAN2, CAN3 | канали gs_usb 0, 1, 2 (`canX`, `canX+1`, `canX+2`) |
| LIN TX, LIN RX (USART3, TJA1021) | PB10, PB11 |
| TJA1021 SLP_N | PB2 |
| Світлодіод STATUS (активність LIN, RX і TX) | PA5 |

- SLP_N керує драйвер `lin-transceiver-gpio`: низький рівень після ввімкнення, високий
  після *Start* у CANgaroo, знову низький після *Stop*.
- Підтяжка commander LIN (INH -> діод -> 1 кОм, C = 1 нФ) встановлюється паянням. Без неї
  плата працює як responder або монітор шини.
- LIN-трансивер встановлено не на всіх платах; без нього кадри LIN повідомляються з
  помилками, на CAN це не впливає.

Перевірено з трьома LIN-адаптерами: CANBRIDGE G473 як монітор шини (довжина кадрів від 1 до 8)
і як responder, два адаптери USBCANFD LIN як commander і responder.

## Збирання

Потрібно: [Zephyr SDK](https://docs.zephyrproject.org/latest/develop/toolchains/zephyr_sdk.html)
1.0.1 або новіший, Python 3.12 або новіший, `west`
(див. [Getting Started Guide](https://docs.zephyrproject.org/latest/develop/getting_started/index.html) Zephyr).

### Новий робочий простір

Проєкт лежить у репозиторії [Zephyr_projects](https://github.com/AlekseyMamontov/Zephyr_projects)
і підключається як додатковий модуль Zephyr. Його `west.yml` створює робочий простір з форків
автора:

- Zephyr: [AlekseyMamontov/Zephyr](https://github.com/AlekseyMamontov/Zephyr), гілка `main`;
- CANnectivity: [AlekseyMamontov/cannectivity](https://github.com/AlekseyMamontov/cannectivity),
  гілка `gs-usb-tx-queue` (виправлення блокування TX у gs_usb, CANnectivity issue #217, ще не
  влите в основний репозиторій).

```bash
west init -m https://github.com/AlekseyMamontov/Zephyr_projects \
  --mf app_cannectivity_lin/west.yml lin-ws
cd lin-ws
west update
west build -p -b usbcanfd_lin Zephyr_projects/app_cannectivity_lin/app -- \
  -DZEPHYR_EXTRA_MODULES=$PWD/Zephyr_projects/app_cannectivity_lin
```

Для плати CANBRIDGE G473 — `-b canbridge_g473`:

```bash
west build -p -b canbridge_g473 Zephyr_projects/app_cannectivity_lin/app -- \
  -DZEPHYR_EXTRA_MODULES=$PWD/Zephyr_projects/app_cannectivity_lin
```

### Наявний робочий простір Zephyr

Якщо у вашому робочому просторі вже є Zephyr і модуль CANnectivity (`west list cannectivity`),
склонуйте в нього `Zephyr_projects` і збирайте так само:

```bash
west build -p -b usbcanfd_lin Zephyr_projects/app_cannectivity_lin/app -- \
  -DZEPHYR_EXTRA_MODULES=$PWD/Zephyr_projects/app_cannectivity_lin
```

Перевірено з Zephyr `1b3f4f14ad20` (4.5.99) і Zephyr SDK 1.0.1.

Збирайте без `--sysbuild`: файли `app/sysbuild*` призначені для MCUboot і поки не використовуються.

Це попередження CMake очікуване й нешкідливе:
`No SOURCES given to Zephyr library: drivers__lin` (драйвер LIN збирається в цьому модулі).

## Прошивання

- **ST-LINK:** `west flash` (OpenOCD).
- **USB DFU:** вхід у ROM-завантажувач через біт опцій `nSWBOOT0`, як описано для
  [USBCANFD SOLO](https://docs.zephyrproject.org/latest/boards/canmodule/usbcanfd_solo/doc/index.html),
  далі прошивка через `dfu-util`.

### canbridge_g473: спершу однобанковий режим flash

У STM32G473CB 128 КБ flash із заводу поділені на два банки по 64 КБ, і другий банк не йде
в адресах одразу за першим. Прошивка більша за 64 КБ, тому в один банк не вміщається. Перед
першим прошиванням переведіть flash в однобанковий режим, один раз для кожної плати.
У STM32CubeProgrammer через ST-LINK:

1. Option bytes -> User Configuration -> зніміть позначку `DBANK` -> **Apply**. Решту
   опцій не змінюйте.
2. Прошийте плату заново: режим банків змінює розмітку flash, старий вміст уже недійсний.

![DBANK без позначки: однобанковий режим](doc/canbridge_g473_single_bank.png)

`usbcanfd_lin` (STM32G431CB) має один банк, для нього це не потрібно.

## Хост

### Linux

CAN FD: драйвер ядра `gs_usb` підключається сам, канал з'являється як `canX`:

```bash
sudo ip link set can0 up type can bitrate 500000 dbitrate 2000000 fd on
```

LIN: CANgaroo працює з LIN-інтерфейсом через libusb. Встановіть правило udev, щоб не
потрібен був root:

```bash
sudo cp 99-usbcanfd-lin.rules /etc/udev/rules.d/
sudo udevadm control --reload && sudo udevadm trigger
```

### CANgaroo

Зберіть [CANgaroo](https://github.com/Schildkroet/CANgaroo) з вихідних кодів (версію з
LindeApiDriver). Адаптер з'являється як `LindeX_CH0`.

- **Setup Interface:** режим LIN Master (з LDF), Slave або Listen only.
- **Window → LIN Control:** кнопки Sleep і Wakeup для кожного каналу LIN.
  У режимі Listen only адаптер ніколи не відповідає на заголовки й не надсилає
  кадри; єдиний виняток — кнопка Wakeup, вона надсилає імпульс пробудження,
  щоб розбудити шину, що спить.
- **Generator View:** *Add Manual* з LIN ID (hex) і DLC, потім *Send* — змінює дані
  publisher-кадру, поки працює розклад.

Тестові LDF для двох адаптерів у `doc/`:

- `test_two_adapters.ldf`: базова перевірка, Master + Slave або Master + Listen only.
- `test_master_empty_slot.ldf`: Master + Slave, слоти без відповіді не мають затримувати
  наступний кадр.
- `test_monitor_lengths.ldf`: Master + Listen only, відповіді довжиною від 1 до 8 байт.

### Windows

Пристрій оголошує WinUSB через дескриптори MS OS 2.0, тож встановлювати драйвер
не має бути потрібно. Ще не перевірено.
- `test_commander_3_responders.ldf`: один commander опитує три responder (чотири адаптери),
  сигнали з фізичними значеннями. У CANgaroo натисніть *Reset Values* у Frame Defaults,
  інакше замість початкових значень надсилаються нулі.

### Утиліти для терміналу: lin-utils

[`tools/lin-utils`](tools/lin-utils) — робота з шиною LIN у терміналі без
CANgaroo, у стилі can-utils. Працюють через libusb з тим самим протоколом lin_usb.

| Утиліта | Що робить |
| --- | --- |
| `lindump` | показує шину як `candump` (монітор, нічого не передає); `-T` — таблиця, рядок на кожен LIN ID, змінені байти зеленим |
| `linsend` | надсилає кадри як `cansend`: `11#0102AABB` як майстер, `30#R8` — запит до слейва, `-s` — відповідати як слейв; `-I` — строгий вузол LIN; `-T` — таблиця |
| `linscan` | знаходить ідентифікатори кадрів, на які відповідає невідомий пристрій |
| `linctl` | інформація про адаптер, команда сну, пробудження |
| `lininfo` | показує, що описано у файлі LDF; той самий LDF беруть `linsend -f`/`lindump -f` |

```bash
cd tools/lin-utils
cmake -B build && cmake --build build
./build/lindump -T             # режим таблиці
./build/linsend 11#0102AABB    # надіслати один кадр як майстер
./build/linctl info            # інформація про адаптер
```

## Відповідність LIN 2.2A

Орієнтир — LIN Specification Package 2.2A. Тепер LIN — це ISO 17987; у виданні 2025 року
master / slave перейменовано на commander / responder.

| Правило | Розділ | Поведінка |
| --- | --- | --- |
| Невикористані біти кадру рецесивні (1) | 2.3.3 | lin-utils заповнюють їх 1; кадри від CANgaroo надсилаються так, як він їх дав |
| 0x3C і 0x3D мають класичну контрольну суму | 2.3.1.5 | завжди, незалежно від версії LIN каналу |
| Слот не обрізається | 2.4.2 | якщо кадр довший за слот, наступний слот починається після нього |
| Нова таблиця розкладу починається з наступного слота | 2.4.3 | зміна таблиці не перериває кадр |
| Слот запиту майстра без запиту мовчить | 2.3.3.4 | `MasterReq` з LDF нічого не надсилає (`3C 00 ..` — це команда сну) |
| Задача слейва публікує, приймає або ігнорує кадр | 2.5.2 | *строгий вузол*; типово читаються всі кадри, для спостереження |
| Немає відповіді — це не помилка у відповіді | 2.5.2.2 | повідомляється окремо; коротка відповідь показується з її байтами |
| Помилка в заголовку — це не кадр | 2.7.4 | не повідомляється |
| Команда сну йде, коли поточний кадр завершено | 7.2.5.2 | канал засинає, лише якщо команду передано, інакше розклад триває |
| Команда сну потребує правильної контрольної суми | 2.6.3 | пошкоджений кадр 0x3C не присипляє канал |

Залишено програмі на комп'ютері: повторення імпульсу пробудження (2.6.2), сон після 4–10 с
тиші на шині (2.6.3), сигнал `response_error` (2.7.3).

Не підтримується: кадри за подією (event triggered), оновлювані спорадичні кадри, команди
конфігурації вузлів з LDF, мережі з вузлами LIN 1.x і 2.x разом (тип контрольної суми
задається на канал).

Відповідь очікується 1,4 довжини кадру плюс 2 мс, а не до наступного слота: адаптер — це
інструмент, а інструменти перевіряють TFrame_Maximum (2.3.2).

### Розширення протоколу

`include/lin_usb/lin_usb_protocol_ext.h` доповнює протокол lin_usb, про це повідомляє прапорець
`0x0020` (`frame-directions` у `linctl info`). CANgaroo його не використовує, для нього нічого
не змінюється.

| Доповнення | Commander | Responder |
| --- | --- | --- |
| direction 2, вимкнено | порожній слот, без заголовка | кадр ігнорується |
| direction 3, автоматична довжина | читати відповідь 1..8 байтів | те саме |
| прапорець шини `0x04`, строгий вузол | - | кадри, яких немає в таблиці, ігноруються, крім 0x3C |

З автоматичною довжиною тип контрольної суми визначається до 7 байтів; 8 байтів перевіряються
за версією LIN.

Таблиці розкладу: 4 x 32 слоти на `usbcanfd_lin`, 4 x 64 на `canbridge_g473`
(`CONFIG_USBD_LIN_USB_SCHEDULE_TABLES`, `CONFIG_USBD_LIN_USB_SCHEDULE_ENTRIES`).

### Версії прошивки (`linctl info`)

- **0.3.0**: напрямки кадрів і строгий вузол, більше слотів розкладу, виправлення після
  звірки з LIN 2.2A (таблиця вище).
- **0.2.0**: мітка часу кадру — це час його заголовка.

## Структура проєкту

| Шлях | Вміст |
| --- | --- |
| `zephyr/module.yml`, `Kconfig`, `CMakeLists.txt` | Модуль Zephyr (board root, DTS root) |
| `boards/canmodule/usbcanfd_lin/` | Опис плати (USBCANFD LIN) |
| `drivers/lin/st/` | Драйвер LIN для USART STM32 (Zephyr LIN API) |
| `dts/bindings/` | Binding'и `st,stm32-lin` і `lin_usb` |
| `subsys/usb/device_next/class/lin_usb.c` | USB-клас lin_usb |
| `include/lin_usb/` | Протокол lin_usb і API класу |
| `app/` | Застосунок CANnectivity + LIN-рушій (`app/src/lin.c`) |
| `app/boards/` | Overlay для плат: `usbcanfd_lin`, `canbridge_g473` |
| `tools/lin-utils/` | Утиліти для комп’ютера: lindump, linsend, linscan, linctl, lininfo (libusb) |
| `doc/*.ldf`, `doc/LDF.uk.md` | Тестові LDF, скрипт для тесту з чотирма адаптерами і опис структури LDF |
| `doc/img/` | Фото плати |

## Upstream

Плату й драйвер LIN запропоновано до Zephyr:
[#128425](https://github.com/zephyrproject-rtos/zephyr/pull/128425) (плата `usbcanfd_lin`) і
[#128426](https://github.com/zephyrproject-rtos/zephyr/pull/128426) (драйвер LIN для STM32 USART,
`st,stm32-lin`). Після того як їх приймуть, копії в цьому модулі буде прибрано, зокрема
тимчасовий вузол `lin3` в overlay для CANBRIDGE G473.

Довідка щодо протоколу lin_usb: прошивка CANgaroo
[STM32G4_TinyUSB_CanLinAio](https://github.com/Schildkroet/CANgaroo/tree/master/firmware/STM32G4_TinyUSB_CanLinAio)
і [docs/usb_interfaces.md](https://github.com/Schildkroet/CANgaroo/blob/master/docs/usb_interfaces.md).

## Подяки

Щира подяка [Schildkroet](https://github.com/Schildkroet) за те, що підтримує
[CANgaroo](https://github.com/Schildkroet/CANgaroo) і розвиває його далі: LindeApiDriver,
протокол lin_usb і його еталонна прошивка зробили можливою LIN-частину цього проєкту.

## Ліцензія

Apache-2.0 (`LICENSE`), крім:

- `include/lin_usb/lin_usb_protocol.h`: MIT, Copyright (c) 2026 Schildkroet, скопійовано без змін
  з прошивки CANgaroo (`LICENSES/MIT.txt`). `lin_usb.c` — порт `lin_usb.c` тієї ж прошивки
  під ліцензією MIT.
- `app/` базується на застосунку CANnectivity, Apache-2.0,
  Copyright (c) 2024-2026 Henrik Brix Andersen.
