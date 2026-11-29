/* Обвязка Zephyr для панели CAN_TFT: CAN (скорость и адрес из 74HC165, фильтры -> k_msgq), watchdog,
 * NVS, таймеры реле и кнопок. Вся логика панели (UI, термостаты) - исходный код проекта, см. panel.c */
#include <zephyr/kernel.h>
#include <zephyr/drivers/can.h>
#include <zephyr/drivers/watchdog.h>
#include <zephyr/kvss/nvs.h>
#include <zephyr/drivers/flash.h>
#include <zephyr/storage/flash_map.h>

const struct device *const can_dev = DEVICE_DT_GET(DT_CHOSEN(zephyr_canbus));
static const struct device *const wdt = DEVICE_DT_GET(DT_ALIAS(watchdog0));
CAN_MSGQ_DEFINE(rx_msgq, 32);

static struct nvs_fs nvs;
static struct k_timer relay_timer, keys_timer;

extern uint32_t panel_early_init(void);
extern uint32_t panel_rx_ids(uint32_t *ids, uint32_t max);
extern void panel_relay_tick(void);
extern void panel_keys_tick(void);
extern int panel_main(void);

static int wdt_channel = -1;
void panel_wdt_feed(void){ if(wdt_channel >= 0) wdt_feed(wdt, wdt_channel); }

static void relay_cb(struct k_timer *t){ panel_relay_tick(); }   /* 500 мс, раньше TIM7  */
static void keys_cb(struct k_timer *t){ panel_keys_tick(); }     /* 5 мс,   раньше TIM14 */

int main(void){
	struct flash_pages_info info;
	uint32_t ids[8], n;

	/* GPIO панели, адрес узла и скорость CAN (74HC165), значения по умолчанию */
	uint32_t bitrate = panel_early_init();

	/* CAN: скорость и фильтры вместо регистров bxCAN */
	can_set_bitrate(can_dev, bitrate);
	n = panel_rx_ids(ids, ARRAY_SIZE(ids));
	for(uint32_t i = 0; i < n; i++){
		const struct can_filter flt = { .id = ids[i], .mask = CAN_STD_ID_MASK };
		can_add_rx_filter_msgq(can_dev, &rx_msgq, &flt);
	}
	can_start(can_dev);

	/* watchdog кормится из главного цикла (panel_wdt_feed вызывается при каждом проходе) */
	struct wdt_timeout_cfg wc = { .window.max = 2000, .flags = WDT_FLAG_RESET_SOC };
	wdt_channel = wdt_install_timeout(wdt, &wc);
	wdt_setup(wdt, WDT_OPT_PAUSE_HALTED_BY_DBG);

	/* NVS: раздел storage_partition (настройки пока не читаются и не пишутся) */
	nvs.flash_device = DEVICE_DT_GET(DT_MTD_FROM_FIXED_PARTITION(DT_NODELABEL(storage_partition)));
	nvs.offset = DT_REG_ADDR(DT_NODELABEL(storage_partition));
	flash_get_page_info_by_offs(nvs.flash_device, nvs.offset, &info);
	nvs.sector_size = info.size; nvs.sector_count = 2;
	nvs_mount(&nvs);

	/* таймеры: задержка реле и опрос кнопок */
	k_timer_init(&relay_timer, relay_cb, NULL);
	k_timer_init(&keys_timer, keys_cb, NULL);
	k_timer_start(&relay_timer, K_MSEC(500), K_MSEC(500));
	k_timer_start(&keys_timer, K_MSEC(5), K_MSEC(5));

	return panel_main();
}
