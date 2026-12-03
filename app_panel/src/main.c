/* Zephyr glue for the CAN_TFT panel: CAN (speed and address from the 74HC165, filters -> k_msgq), watchdog,
 * NVS, relay and key timers. All panel logic (UI, thermostats) is the project's original code, see panel.c */
#include <zephyr/kernel.h>
#include <zephyr/drivers/can.h>
#include <zephyr/drivers/watchdog.h>
#include <zephyr/kvss/nvs.h>
#include <zephyr/drivers/flash.h>
#include <zephyr/storage/flash_map.h>

const struct device *const can_dev = DEVICE_DT_GET(DT_CHOSEN(zephyr_canbus));
static const struct device *const wdt = DEVICE_DT_GET(DT_ALIAS(watchdog0));
CAN_MSGQ_DEFINE(rx_msgq, 128);   /* 128 frames * 16 bytes = 2 KB RAM */

static struct nvs_fs nvs;
static struct k_timer relay_timer, keys_timer;

/* Receive: the callback puts the frame into the queue and counts frames that did not fit (the panel cannot keep up with the bus) */
static atomic_t rx_lost;
static void rx_cb(const struct device *dev, struct can_frame *f, void *user){
	if(k_msgq_put(&rx_msgq, f, K_NO_WAIT)) atomic_inc(&rx_lost);
}
uint32_t panel_rx_lost(void){ return (uint32_t)atomic_get(&rx_lost); }
uint8_t  panel_rx_idle(void){ return k_msgq_num_used_get(&rx_msgq) == 0; }
uint32_t panel_ms(void){ return k_uptime_get_32(); }

/* CAN frame viewer: while the screen is open all bus frames are accepted (standard and extended). */
static int view_flt_std = -1, view_flt_ext = -1;

void panel_view_can(uint8_t on){
	if(on){
		const struct can_filter all_std = { .id = 0, .mask = 0 };
		const struct can_filter all_ext = { .id = 0, .mask = 0, .flags = CAN_FILTER_IDE };
		if(view_flt_std < 0) view_flt_std = can_add_rx_filter(can_dev, rx_cb, NULL, &all_std);
		if(view_flt_ext < 0) view_flt_ext = can_add_rx_filter(can_dev, rx_cb, NULL, &all_ext);
	}else{
		if(view_flt_std >= 0){ can_remove_rx_filter(can_dev, view_flt_std); view_flt_std = -1; }
		if(view_flt_ext >= 0){ can_remove_rx_filter(can_dev, view_flt_ext); view_flt_ext = -1; }
	}
}

extern uint32_t panel_early_init(void);
extern uint32_t panel_rx_ids(uint32_t *ids, uint32_t max);
extern void panel_relay_tick(void);
extern void panel_keys_tick(void);
extern int panel_main(void);

static int wdt_channel = -1;
void panel_wdt_feed(void){ if(wdt_channel >= 0) wdt_feed(wdt, wdt_channel); }

static void relay_cb(struct k_timer *t){ panel_relay_tick(); }   /* 500 ms, was TIM7  */
static void keys_cb(struct k_timer *t){ panel_keys_tick(); }     /* 5 ms,   was TIM14 */

int main(void){
	struct flash_pages_info info;
	uint32_t ids[8], n;

	/* Panel GPIO, node address and CAN speed (74HC165), default settings */
	uint32_t bitrate = panel_early_init();

	/* CAN: bit rate and filters instead of bxCAN registers */
	can_set_bitrate(can_dev, bitrate);
	n = panel_rx_ids(ids, ARRAY_SIZE(ids));
	for(uint32_t i = 0; i < n; i++){
		const struct can_filter flt = { .id = ids[i], .mask = CAN_STD_ID_MASK };
		can_add_rx_filter(can_dev, rx_cb, NULL, &flt);
	}
	can_start(can_dev);

	/* the watchdog is fed from the main loop (panel_wdt_feed is called on every pass) */
	struct wdt_timeout_cfg wc = { .window.max = 2000, .flags = WDT_FLAG_RESET_SOC };
	wdt_channel = wdt_install_timeout(wdt, &wc);
	wdt_setup(wdt, WDT_OPT_PAUSE_HALTED_BY_DBG);

	/* NVS: storage_partition (settings are not read or written yet) */
	nvs.flash_device = DEVICE_DT_GET(DT_MTD_FROM_FIXED_PARTITION(DT_NODELABEL(storage_partition)));
	nvs.offset = DT_REG_ADDR(DT_NODELABEL(storage_partition));
	flash_get_page_info_by_offs(nvs.flash_device, nvs.offset, &info);
	nvs.sector_size = info.size; nvs.sector_count = 2;
	nvs_mount(&nvs);

	/* timers: relay delay and key polling */
	k_timer_init(&relay_timer, relay_cb, NULL);
	k_timer_init(&keys_timer, keys_cb, NULL);
	k_timer_start(&relay_timer, K_MSEC(500), K_MSEC(500));
	k_timer_start(&keys_timer, K_MSEC(5), K_MSEC(5));

	return panel_main();
}
