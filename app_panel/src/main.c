/* Zephyr glue for the CAN_TFT panel: CAN (bit rate and address from the settings, filters -> k_msgq), watchdog,
 * NVS, relay and key timers. All panel logic (UI, thermostats) is the project's original code, see panel.c */
#include <zephyr/kernel.h>
#include <zephyr/drivers/can.h>
#include <zephyr/drivers/watchdog.h>
#include <zephyr/kvss/nvs.h>
#include <zephyr/drivers/flash.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/printk.h>
#include <zephyr/version.h>
#include <soc.h>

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

/* CAN controller state changes for the terminal. The CAN interrupt only stores the state (no printk in the ISR);
 * the text is printed by can_state_report() from the interface thread, the lowest priority one. */
#define CAN_STATE_REPORT_INTERVAL_MS 100   // at most one line per 100 ms when the state flickers on a bad bus

static struct can_state_change_callback can_state_change_callback;
static atomic_t can_state_last;              // last state from the interrupt
static atomic_t can_state_error_counters;    // TX error counter << 8 | RX error counter
static atomic_t can_state_change_count;      // changes not reported yet
static uint32_t can_state_report_time;

static const char* can_state_name(enum can_state state){
	switch(state){
	case CAN_STATE_ERROR_ACTIVE:  return "OK";
	case CAN_STATE_ERROR_WARNING: return "warning";
	case CAN_STATE_ERROR_PASSIVE: return "error-passive";
	case CAN_STATE_BUS_OFF:       return "bus-off";
	case CAN_STATE_STOPPED:       return "stopped";
	default:                      return "unknown";
	}
}

/* CAN interrupt: remember the state, nothing else */
static void can_state_changed(const struct device *device, struct can_state_change_callback *callback,
			      enum can_state state, struct can_bus_err_cnt error_counters){
	atomic_set(&can_state_last, state);
	atomic_set(&can_state_error_counters, (error_counters.tx_err_cnt << 8) | error_counters.rx_err_cnt);
	atomic_inc(&can_state_change_count);
}

/* Interface thread, every pass: print the latest state; when it changed several times in between, say how many */
void can_state_report(void){
	uint32_t now = k_uptime_get_32();

	if(atomic_get(&can_state_change_count) == 0) return;
	if(now - can_state_report_time < CAN_STATE_REPORT_INTERVAL_MS) return;
	can_state_report_time = now;

	uint32_t changes  = (uint32_t)atomic_set(&can_state_change_count, 0);
	uint32_t counters = (uint32_t)atomic_get(&can_state_error_counters);

	// "CAN     error-passive TX 0 RX 255 x2": at most 39 characters, one line
	printk("CAN     %s TX %u RX %u", can_state_name((enum can_state)atomic_get(&can_state_last)),
	       (counters >> 8) & 0xFF, counters & 0xFF);
	if(changes > 1) printk(" x%u", changes);
	printk("\n");
}

/* Start-up lines of the terminal. The screen has 40 columns: a label of 8 characters, then the value,
 * so every line fits without wrapping. */
static void microcontroller_information_print(void){
	char soc_name[sizeof(CONFIG_SOC)];
	uint16_t flash_size_kilobytes = *(volatile uint16_t*)FLASHSIZE_BASE;      // from the chip itself
	const volatile uint32_t* unique_identifier = (const volatile uint32_t*)UID_BASE;

	for(uint32_t index = 0; index < sizeof(CONFIG_SOC); index++){            // "stm32f072xb" -> "STM32F072XB"
		char character = CONFIG_SOC[index];
		soc_name[index] = (character >= 'a' && character <= 'z') ? character - 'a' + 'A' : character;
	}

	printk("Zephyr  RTOS %s\n", KERNEL_VERSION_STRING);
	printk("MCU     %s, %u MHz, %u KB\n", soc_name, sys_clock_hw_cycles_per_sec() / 1000000, flash_size_kilobytes);
	printk("UID     %08X %08X %08X\n", unique_identifier[0], unique_identifier[1], unique_identifier[2]);
}

extern uint32_t panel_rx_ids(uint32_t *ids, uint32_t max);
extern uint32_t can_id;          /* node address, panel.c */
extern uint32_t can_speed;       /* 0 - 500 kbit/s, 1 - 1 Mbit/s, panel.c */

/* Receive filters for the identifiers of the settings (Stanok); kept so they can be replaced at run time */
static int can_receive_filter_handles[8];
static uint32_t can_receive_filter_count;

static void can_receive_filters_install(void){
	uint32_t ids[8];

	for(uint32_t index = 0; index < can_receive_filter_count; index++){
		if(can_receive_filter_handles[index] >= 0) can_remove_rx_filter(can_dev, can_receive_filter_handles[index]);
	}
	can_receive_filter_count = panel_rx_ids(ids, ARRAY_SIZE(ids));
	for(uint32_t index = 0; index < can_receive_filter_count; index++){
		const struct can_filter filter = { .id = ids[index], .mask = CAN_STD_ID_MASK };
		can_receive_filter_handles[index] = can_add_rx_filter(can_dev, rx_cb, NULL, &filter);
	}
}

/* CAN settings changed in the menu: new bit rate and filters (the controller must be stopped to change the bit rate) */
void panel_can_reconfigure(void){
	uint32_t bitrate = can_speed ? 1000000 : 500000;

	can_stop(can_dev);
	can_set_bitrate(can_dev, bitrate);
	can_receive_filters_install();
	can_start(can_dev);
	printk("CAN     %u kbit/s, node-ID 0x%02X (new)\n", bitrate / 1000, can_id);
}

extern uint32_t panel_early_init(void);
extern void panel_settings_storage_set(struct nvs_fs* storage);
extern void panel_relay_tick(void);
extern void panel_keys_tick(void);
extern int panel_main(void);

static int wdt_channel = -1;

/* Threads. The panel code is split in two halves (panel.c):
 *  - process half (hw_step): CAN frames, thermostats, relay, PDO - thread `hw`, higher priority;
 *  - interface half (ui_step): keys, menus, drawing, frame viewer - the main thread, lower priority (the only user of the TFT).
 * panel_lock() is held by the process half during every pass and by the interface half while a key handler runs (it changes
 * settings and thermostat state), so the two never modify the shared state at the same time. Drawing does not hold the lock. */
#define HW_STACK_SIZE 1024
#define HW_PRIORITY   5          /* the main thread has CONFIG_MAIN_THREAD_PRIORITY = 7 (lower) */
K_MUTEX_DEFINE(panel_mtx);
K_THREAD_STACK_DEFINE(hw_stack, HW_STACK_SIZE);
static struct k_thread hw_thread;
extern void panel_hw_loop(void);

void panel_lock(void){   k_mutex_lock(&panel_mtx, K_FOREVER); }
void panel_unlock(void){ k_mutex_unlock(&panel_mtx); }
void panel_idle(void){   k_msleep(2); }   /* both halves yield here; keys are polled by a 5 ms timer */

static void hw_entry(void *a, void *b, void *c){ panel_hw_loop(); }
void panel_start_hw(void){
	k_thread_create(&hw_thread, hw_stack, K_THREAD_STACK_SIZEOF(hw_stack), hw_entry, NULL, NULL, NULL, HW_PRIORITY, 0, K_NO_WAIT);
#ifdef CONFIG_THREAD_NAME
	k_thread_name_set(&hw_thread, "hw");    /* only with CONFIG_THREAD_NAME=y; it pulls in extra options, so it is off here */
#endif
}

/* The watchdog is fed only when both halves have run since the last feed: a hang of either thread resets the module */
static atomic_t alive_bits;
void panel_alive(uint8_t who){
	atomic_or(&alive_bits, 1 << who);
	if((atomic_get(&alive_bits) & 3) == 3){
		atomic_and(&alive_bits, ~3);
		if(wdt_channel >= 0) wdt_feed(wdt, wdt_channel);
	}
}

static void relay_cb(struct k_timer *t){ panel_relay_tick(); }   /* 100 ms: relay delay in steps of 0.1 s (was 500 ms, TIM7) */
static void keys_cb(struct k_timer *t){ panel_keys_tick(); }     /* 5 ms,   was TIM14 */

int main(void){
	struct flash_pages_info info;

	microcontroller_information_print();         // first terminal lines: Zephyr, MCU, UID

	/* NVS first: the saved settings (node address, CAN speed, sources) are needed before CAN starts */
	nvs.flash_device = DEVICE_DT_GET(DT_MTD_FROM_FIXED_PARTITION(DT_NODELABEL(storage_partition)));
	nvs.offset = DT_REG_ADDR(DT_NODELABEL(storage_partition));
	flash_get_page_info_by_offs(nvs.flash_device, nvs.offset, &info);
	nvs.sector_size = info.size; nvs.sector_count = 2;
	int nvs_result = nvs_mount(&nvs);
	if(nvs_result == 0) panel_settings_storage_set(&nvs);
	else printk("NVS     mount failed (%d)\n", nvs_result);   // only a problem is worth a line

	/* Panel GPIO, default settings, then the saved ones; the node address and CAN speed come from the settings */
	uint32_t bitrate = panel_early_init();

	/* CAN: bit rate and filters instead of bxCAN registers */
	can_set_bitrate(can_dev, bitrate);
	can_receive_filters_install();
	can_init_state_change_callback(&can_state_change_callback, can_state_changed);
	can_add_state_change_callback(can_dev, &can_state_change_callback);
	can_start(can_dev);
	printk("CAN     %u kbit/s, node-ID 0x%02X\n", bitrate / 1000, can_id);

	/* the watchdog is fed by panel_alive() when both threads have run */
	struct wdt_timeout_cfg wc = { .window.max = 2000, .flags = WDT_FLAG_RESET_SOC };
	wdt_channel = wdt_install_timeout(wdt, &wc);
	wdt_setup(wdt, WDT_OPT_PAUSE_HALTED_BY_DBG);

	/* timers: relay delay and key polling */
	k_timer_init(&relay_timer, relay_cb, NULL);
	k_timer_init(&keys_timer, keys_cb, NULL);
	k_timer_start(&relay_timer, K_MSEC(100), K_MSEC(100));
	k_timer_start(&keys_timer, K_MSEC(5), K_MSEC(5));

	return panel_main();
}
