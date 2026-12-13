# esp32_web — MULTI CANBRIDGE ESP32-S3 Wi-Fi web demo

ESP32-S3 starts a Wi-Fi access point and a small web server.

| | |
|---|---|
| Wi-Fi SSID | `MULTI_CANBRIDGE` |
| Password | `multicanbridge` |
| Page | http://192.168.4.1/ |

The page shows uptime, chip temperature, AP clients, and switches the status LED (IO1).
API: `GET /api/status` (JSON), `POST /api/led` with body `on` / `off` / `toggle`.

## Build (from the Zephyr workspace root)

    west build -p -d build/esp32_web -b multi_canbridge/esp32s3/procpu <path>/multi_canbridge/esp32_web

Optional: also connect to a home network (the page is then reachable from the LAN too):

    west build -p -d build/esp32_web -b multi_canbridge/esp32s3/procpu <path>/multi_canbridge/esp32_web \
        -- -DCONFIG_APP_STA_SSID=\"MyWiFi\" -DCONFIG_APP_STA_PSK=\"secret\"

## Flash (Type-C, native USB-Serial/JTAG)

    west flash -d build/esp32_web

or the prebuilt image, without Zephyr:

    esptool --chip esp32s3 -p /dev/ttyACM0 -b 921600 write-flash 0x0 esp32_web_zephyr.bin

Log: `west espressif monitor` or `picocom -b 115200 /dev/ttyACM0`.

---

# esp32_web — веб-демо Wi-Fi для ESP32-S3 на MULTI CANBRIDGE

ESP32-S3 поднимает точку доступа Wi-Fi `MULTI_CANBRIDGE` (пароль `multicanbridge`) и веб-сервер на http://192.168.4.1/.
Страница показывает аптайм, температуру чипа, число клиентов AP и управляет светодиодом статуса (IO1).
Сборка и прошивка — команды выше; готовый образ прошивается по адресу 0x0.
