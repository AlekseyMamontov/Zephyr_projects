
/* Panel logic: screens, thermostats, relay delay, product counter, CAN frame viewer.
 * Ported from the bare-metal (CMSIS) firmware of this panel; this file is now the source, edit it directly.
 * Hardware access that is not register level (clocks, bxCAN, timers, watchdog, NVS) lives in src/main.c. */
#include <zephyr/kernel.h>
#include <zephyr/drivers/can.h>
#include <zephyr/sys/reboot.h>
#include <string.h>
#undef IDENTITY   /* Zephyr macro; CANOpen.h redefines it with its own value */
#include "main.h"
#include "tft_detect_controller.h"
#include "terminal.h"
#include "slot_panel.h"
#include <zephyr/kvss/nvs.h>

extern struct k_msgq rx_msgq;
extern const struct device *const can_dev;
extern uint32_t can_id;
extern uint8_t NMT_command, NMT_status;
static uint8_t nmt_reset_requested;    // NMT "reset node" received, see nmt_reset_service

/* Receive a frame from the Zephyr queue. NMT frames (id 0) are handled here (previously in the CEC_CAN handler)
 * and are also returned so that they reach the frame viewer. */
static uint8_t zephyr_read_can(struct CAN_frame *fr, k_timeout_t wait){
	struct can_frame f;
	while(k_msgq_get(&rx_msgq,&f,wait) == 0){
		if((f.flags & CAN_FRAME_RTR) || f.dlc == 0) continue;
		if(f.id == 0 && !(f.flags & CAN_FRAME_IDE)){                 /* CiA 301: byte 0 - command, byte 1 - node address (0 = all nodes) */
			if(f.dlc >= 2 && (f.data[1] == 0 || f.data[1] == can_id)){
				NMT_command = f.data[0];
				switch(NMT_command){
				case NMT_start: NMT_status = NMT_status_Operational; break;
				case NMT_pre_operational: NMT_status = NMT_status_Pre_Operational; break;
				case NMT_stop: NMT_status = NMT_status_Stopped; break;
				case NMT_reset: nmt_reset_requested = 1; break;
				default: break;
				}
			}
		}
		fr->id = f.id; fr->dlc = f.dlc; fr->ext = (f.flags & CAN_FRAME_IDE) ? 1 : 0; memcpy(fr->msg,f.data,8);
		return 0;
	}
	return 1;
}

/* Send through the CAN driver instead of writing the bxCAN registers (0 - queued, 1 - busy).
 * The callback is mandatory: with NULL can_send blocks until the frame is acknowledged, and without a CAN bus
 * there is never an acknowledge (the main loop would hang and the IWDG would reset the module). */
static void tx_done(const struct device *d, int err, void *arg){ }

uint8_t CAN_transmit (CAN_TxMailBox_TypeDef *tx){
	struct can_frame f = { .id = tx->TIR >> 21, .dlc = tx->TDTR & 0x0F };
	uint32_t lo = tx->TDLR, hi = tx->TDHR;
	memcpy(&f.data[0],&lo,4); memcpy(&f.data[4],&hi,4);
	return can_send(can_dev,&f,K_NO_WAIT,tx_done,NULL) ? 1 : 0;
}

/* USER CODE BEGIN Includes */



// Init block
struct Ram_to_Flash_block Stanok;

// CAN object
struct CAN_frame  RAM_can_frames[MAX_BUFFER_CAN];
struct CAN_buffer TFT_can_buffer;

// Input Keys
uint16_t tft_keys[3] = {0xffff,0xffff,0xffff}; // shift reg
uint8_t buffer_keys[MAX_BUFFER_KEY];
struct KEY_buffer TFT_panel_keys;


/* Display controller chosen at build time (Kconfig "TFT display controller") */
#if defined(CONFIG_TFT_CONTROLLER_ILI9486)
#define TFT_INIT_SEQUENCE init_ili9486
#elif defined(CONFIG_TFT_CONTROLLER_ILI9488)
#define TFT_INIT_SEQUENCE init_ili9488
#elif defined(CONFIG_TFT_CONTROLLER_ST7796S)
#define TFT_INIT_SEQUENCE init_st7796s
#elif defined(CONFIG_TFT_CONTROLLER_R61581_V2)
#define TFT_INIT_SEQUENCE r61581_v2
#else
#define TFT_INIT_SEQUENCE init_r61581
#endif

struct TFT_panel TFT_CAN_module={

	.init_tft = TFT_INIT_SEQUENCE,
	.screens = 	&Screen1,
    .window = 	&Panel_win,
	.msg_can_buffer = &TFT_can_buffer,
	.keys_buffer = 	  &TFT_panel_keys,

};





// Input CAN_GPIO

#define PRODUCT_COUNTER 1
#define CYLINDR 		2
#define KNOPKA 			4

uint16_t input_old = PRODUCT_COUNTER|CYLINDR|KNOPKA;
uint16_t input_new = PRODUCT_COUNTER|CYLINDR|KNOPKA;


// CanOpen block

uint32_t can_id,can_speed,
		 idRxPDO1,idRxPDO2,idRxPDO3,idRxPDO4,
		 idTxPDO1,idTxPDO2,idTxPDO3,idTxPDO4,
		 idRxSDO,idTxSDO,heartbroken;

uint8_t  NMT_command = 0,NMT_status = NMT_status_Operational,
		 sendTxPDO1 = 0 ;

//........... Building the data block ..........

uint8_t status_obj[8]={0};
uint32_t
matrix_data_frame [2]={0},
punch_data_frame  [2]={0},
counter_data_frame[2]={0},
cylindr_data_frame[2]={0},
button_data_frame [2]={0};
volatile uint32_t relay_delay = 0;

struct Data_can_msg
msg_matrix={

		.data_msg =  &matrix_data.data,
		.id_msg = 	 &Stanok.id_matrix,
		.data_frame = matrix_data_frame,
        .mask_frame = Stanok.matrix_mask,
		.bit_offset = &Stanok.bit_offset[0],
		.status = &w_matrix_temp.status,
},
msg_punch={

		.data_msg = &punch_data.data,
		.id_msg = 	&Stanok.id_punch,
		.data_frame = punch_data_frame,
        .mask_frame = Stanok.punch_mask,
		.bit_offset = &Stanok.bit_offset[1],
		.status = &w_punch_temp.status,

},
msg_counter={

		.data_msg = &counter_data.data,
		.id_msg = 	&Stanok.id_counter,
		.data_frame = counter_data_frame,
        .mask_frame = Stanok.counter_mask,
		.bit_offset = &Stanok.bit_offset[2],
		.status = &w_counter_data.status,
},
msg_cylindr={

		.data_msg = &w_cylindr_animation.data,
		.id_msg = 	&Stanok.id_cylindr,
		.data_frame = cylindr_data_frame,
        .mask_frame = Stanok.cylindr_mask,
		.bit_offset = &Stanok.bit_offset[3],
		.status = &w_cylindr.status,

},
msg_button={

		.data_msg = &txt_button.data,// &button_data.data,
		.id_msg = 	&Stanok.id_button,
		.data_frame = button_data_frame,
        .mask_frame = Stanok.button_mask,
		.bit_offset = &Stanok.bit_offset[4],
		.status = &w_button.status,

};

struct Block_Thermostat
matrix_thermostat ={

	  .current_temp = &matrix_data.data,
      .on_temp = &Stanok.matrix_on_temp,
	  .off_temp =&Stanok.matrix_off_temp,
	  .msg_on = &Stanok.msg_matrix_on,
	  .msg_off =&Stanok.msg_matrix_off,
	  .stat = &Stanok.stat_matrix,
	  .text_on = matrix_on+4,
	  .text_off = matrix_off+4,
	  .n_symvol = 4,

},
punch_thermostat ={

	  .current_temp = &punch_data.data,
	  .on_temp = &Stanok.punch_on_temp,
	  .off_temp =&Stanok.punch_off_temp,
	  .msg_on = &Stanok.msg_punch_on,
	  .msg_off =&Stanok.msg_punch_off,
	  .stat = &Stanok.stat_punch,
	  .text_on = punch_on+4,
	  .text_off = punch_off+4,
	  .n_symvol = 4,

};

struct Rele_Delay
push_pnevmocylindr ={

		.time_100ms = &Stanok.time_ms,
		.msg_on  = &Stanok.msg_delay_on,
		.msg_off = &Stanok.msg_delay_off,
		.stat    = &Stanok.stat_delay,

};


const struct Ram_to_Flash_block defStanok={

		.counter_wr_flash = 0,

		// thermostat matrix
		.matrix_on_temp = 200,
		.matrix_off_temp = 205,
		.msg_matrix_on = {
				.TIR  = ((rxPDO1+3)<<21)| 0x01,
				.TDTR = 2,
				.TDLR = 0x0101, // ff - mask, 01 - relay bit
				.TDHR = 0,
		},
		.msg_matrix_off = {
				.TIR  = ((rxPDO1+3)<<21)| 0x01,
				.TDTR = 2,
				.TDLR = 0x0100, // ff - mask, 01 - relay bit
				.TDHR = 0,
		},
		// thermostat punch
		.punch_on_temp = 200,
		.punch_off_temp = 205,
		.msg_punch_on= {
				.TIR  = ((rxPDO1+3)<<21)| 0x01,
				.TDTR = 2,
				.TDLR = 0x0202, // ff - mask, 01 - relay bit
				.TDHR = 0,
		},
		.msg_punch_off= {
				.TIR  = ((rxPDO1+3)<<21)| 0x01,
				.TDTR = 2,
				.TDLR = 0x0200, // ff - mask, 01 - relay bit
				.TDHR = 0,
		},

		// rele_delay;
		.time_ms = 40,          // relay delay in 100 ms steps: 4.0 s (was 8 ticks of 0.5 s)
		.msg_delay_on = {
				.TIR  = ((rxPDO1+3)<<21)| 0x01,
				.TDTR = 2,
				.TDLR = 0x0404, // ff - mask, 01 - relay bit
				.TDHR = 0,
		},
		.msg_delay_off= {
				.TIR  = ((rxPDO1+3)<<21)| 0x01,
				.TDTR = 2,
				.TDLR = 0x0400, // ff - mask, 01 - relay bit
				.TDHR = 0,
		},

		.stat_matrix = 0,
		.correct_temp_matrix = 0,
		.stat_punch = 0,
		.correct_temp_punch = 0,
	    .stat_delay = 0,

		// node address and bus speed (menu / SDO)
		.node_id = 1,
		.can_speed = 0,

	    // id_msg_object
	    .id_matrix = txPDO2+0x03,
	    .matrix_mask ={0x0000FFFF,0},

	    .id_punch = txPDO2+0x03,
	    .punch_mask= {0xFFFF0000,0},

	    .id_counter = txPDO1+0x03,
	    .counter_mask ={0x01,0},

	    .id_cylindr = txPDO1+0x03,
	    .cylindr_mask ={0x01,0},

	    .id_button = txPDO1+0x03,
	    .button_mask ={0x02,0},

	    .id_mains = txPDO1+0x03,
	    .mains_mask ={0x40,0},       // bit 6: 0 - mains present

	    .bit_offset = {0,16,0,0,2},//matrix,punch,counter,cylindr,button
	    .status_object = {0},
	    .heartbeat_period_ms = 1000,
	    .sdo_operational_access = 0,     // SDO only in the setup mode (pre-operational), off while the machine works
	    .language = 0,                   // Ukrainian interface

};

/* CAN link indicator at the bottom of the screen: while the bus is unavailable (no frame acknowledgements -> error passive
 * or bus-off), "no can connect" is shown instead of the key hints */
static uint8_t link_shown = 2;   // 0 - message, 1 - key hints, 2 - unknown

void link_indicator_update(void){

	if(TFT_CAN_module.screens != &Screen1){ link_shown = 2; return; }   // the line exists only on Screen1

	uint8_t link_ok = (CAN->ESR & (CAN_ESR_EPVF | CAN_ESR_BOFF)) ? 0 : 1;
	if(link_ok == link_shown) return;

	link_shown = link_ok;
	tft_print_widget(&TFT_CAN_module, link_ok ? MENU_BUILD : NOCAN_BUILD);
}

/* ---- CAN frame viewer: the process is not serviced ----
 * While the viewer screen is open the main loop only receives frames and prints them (+ keys and counters).
 * Thermostats and relays are not processed, so on entry the heaters and the relay are switched off once
 * (otherwise they would stay on without control). After leaving, the thermostats decide by temperature on their own. */
/* Threads: the process half (hw_step) runs in the `hw` thread, the interface half (ui_step) in the main thread.
 * The mutex, the thread and the watchdog feeding live in src/main.c. */
#define PANEL_ALIVE_HW 0
#define PANEL_ALIVE_UI 1
void panel_start_hw(void);        // create the `hw` thread (src/main.c)
void panel_lock(void);            // shared state: settings, thermostat and relay flags
void panel_unlock(void);
void panel_alive(uint8_t who);    // mark this half alive (the watchdog needs both)
void panel_idle(void);            // sleep until the next pass
void panel_hw_loop(void);         // thread entry, see below

static uint8_t view_off_pending;          // what is not sent yet: 1 - die, 2 - punch, 4 - relay
static uint8_t view_was_on;               // what was on at entry: 1 - die, 2 - punch
static uint8_t view_on_pending;           // what must be switched back on after leaving (the same bits)

/* Heaters and the cylinder relay are considered off (the OFF commands are sent by the caller) */
static void machine_outputs_state_clear(void){

	relay_delay = 0;                          // first: the 100 ms timer must not ask for anything after this
	*(matrix_thermostat.stat) &= ~THERMO_ON_OFF;
	*(punch_thermostat.stat)  &= ~THERMO_ON_OFF;
	*(push_pnevmocylindr.stat) &= ~(RELE_ON | RELE_SEND_ON | RELE_SEND_OFF);
}

/* Send the OFF commands of the outputs in `pending` (1 - matrix, 2 - punch, 4 - relay); returns what is not in the
 * transmit queue yet */
static uint8_t machine_outputs_off_send(uint8_t pending){

	if((pending & 1) && !CAN_transmit(matrix_thermostat.msg_off))  pending &= ~1;
	if((pending & 2) && !CAN_transmit(punch_thermostat.msg_off))   pending &= ~2;
	if((pending & 4) && !CAN_transmit(push_pnevmocylindr.msg_off)) pending &= ~4;
	return pending;
}

static void view_can_machine_off(void){
	view_off_pending = 1 | 2 | 4;
	view_was_on = ((*(matrix_thermostat.stat) & THERMO_ON_OFF) ? 1 : 0) |
	              ((*(punch_thermostat.stat)  & THERMO_ON_OFF) ? 2 : 0);
	machine_outputs_state_clear();
}

// after leaving: switch back on the heaters that were on (inside the on..off hysteresis the thermostat will not switch them on itself)
static void view_can_resume(void){
	if(!view_on_pending) return;
	if((view_on_pending & 1) && !CAN_transmit(matrix_thermostat.msg_on)){ *(matrix_thermostat.stat) |= THERMO_ON_OFF; view_on_pending &= ~1; }
	if((view_on_pending & 2) && !CAN_transmit(punch_thermostat.msg_on)){  *(punch_thermostat.stat)  |= THERMO_ON_OFF; view_on_pending &= ~2; }
}

static void view_can_service(void){
	view_off_pending = machine_outputs_off_send(view_off_pending);   // repeated until all three are in the transmit queue
	panel_lock();
	Screen_view_can_keys(&TFT_CAN_module);
	panel_unlock();
}

/* ---- Machine at work / stopped ----
 * The machine works only in the NMT state Operational and with the main screen or the terminal open. In the menu, in the
 * settings screens, in the setup mode (Pre-operational) and in Stopped it is stopped: heaters and cylinder relay off,
 * the machine button ignored. So settings never change under a working machine. Temperatures are still received and
 * shown. Afterwards the thermostats decide by temperature on their own, the relay waits for a new press of the button. */
static volatile uint8_t machine_stopped;       // 1 - stopped, see above
static uint8_t machine_off_pending;            // OFF commands not sent yet: 1 - matrix, 2 - punch, 4 - relay
static uint8_t machine_button_accepted;        // the button was pressed while the machine worked

static uint8_t machine_work_allowed(void){

	return NMT_status == NMT_status_Operational &&
	       (TFT_CAN_module.screens == &Screen1 || TFT_CAN_module.screens == &Screen_terminal);
}

static void machine_stop_service(void){

	if(!machine_stopped){                          // just stopped
		machine_stopped = 1;
		machine_off_pending = 1 | 2 | 4;
		machine_button_accepted = 0;
		view_on_pending = 0;                       // the viewer must not switch the heaters back on
		machine_outputs_state_clear();
	}
	machine_off_pending = machine_outputs_off_send(machine_off_pending);
}

/* NMT "reset node" (000: 81 node): outputs off, then restart with the settings saved in flash.
 * Waits until a running SDO "save" / "load" is finished and answered. */
static uint8_t panel_sdo_command_running(void);

static void nmt_reset_service(void){

	uint8_t pending = 1 | 2 | 4;

	if(!nmt_reset_requested || panel_sdo_command_running()) return;

	for(uint8_t attempt = 0; attempt < 20 && pending; attempt++){
		pending = machine_outputs_off_send(pending);
		if(pending) k_msleep(1);
	}
	k_msleep(10);                                  // the last frames leave the mailboxes
	sys_reboot(SYS_REBOOT_COLD);
}

/* ---- Bus flood watch: who sends too many frames ----
 * Normal traffic to the panel is a few frames a second (PLC every 500 ms, NMT and SDO now and then). The process
 * thread counts the received frames per identifier for one second; above CAN_FLOOD_FRAMES_PER_SECOND the busiest
 * identifier is reported to the terminal once a second ("CAN     flood 0x283 1520/s"), and when the traffic is normal
 * again "CAN     flood over". Frames lost because the receive queue was full are reported too ("CAN     rx lost 37").
 * Typical causes: a test script or a log replay on a PC, a PLC that sends in a loop. */
#define CAN_FLOOD_FRAMES_PER_SECOND  200
#define CAN_FLOOD_IDENTIFIERS        8      // the receive filters pass at most 7 identifiers, + 1 for the rest
#define CAN_FLOOD_FRAMES_IN_ROW      16     // the process thread yields at least every 16 frames in a row

struct can_flood_counter{
	uint32_t identifier;
	uint16_t frames;
};
static struct can_flood_counter can_flood_counters[CAN_FLOOD_IDENTIFIERS];
static uint32_t can_flood_window_start;

/* the report, written by the process thread, printed by the interface thread */
static volatile uint32_t can_flood_report_identifier;
static volatile uint32_t can_flood_report_frames;     // 0 - no flood
static volatile uint8_t  can_flood_report_pending;

static void can_flood_frame_count(uint32_t identifier){

	uint8_t number;

	for(number = 0; number < CAN_FLOOD_IDENTIFIERS - 1; number++){
		if(can_flood_counters[number].frames == 0) can_flood_counters[number].identifier = identifier;
		if(can_flood_counters[number].identifier == identifier) break;
	}
	if(can_flood_counters[number].frames < 0xFFFF) can_flood_counters[number].frames++;   // the last one: all others
}

/* Once a second: is the bus flooded with our identifiers? */
static void can_flood_window_check(void){

	uint32_t now = panel_ms();
	uint32_t total = 0, busiest_frames = 0, busiest_identifier = 0;

	if(now - can_flood_window_start < 1000) return;
	can_flood_window_start = now;

	for(uint8_t number = 0; number < CAN_FLOOD_IDENTIFIERS; number++){
		total += can_flood_counters[number].frames;
		if(can_flood_counters[number].frames > busiest_frames){
			busiest_frames = can_flood_counters[number].frames;
			busiest_identifier = can_flood_counters[number].identifier;
		}
		can_flood_counters[number].frames = 0;
	}
	if(total > CAN_FLOOD_FRAMES_PER_SECOND){
		can_flood_report_identifier = busiest_identifier;
		can_flood_report_frames = busiest_frames;
		can_flood_report_pending = 1;
	}else if(can_flood_report_frames){              // it was flooded, now it is not
		can_flood_report_frames = 0;
		can_flood_report_pending = 1;
	}
}

/* Interface thread */
static void can_flood_report(void){

	static uint32_t lost_reported;
	uint32_t lost = panel_rx_lost();

	if(can_flood_report_pending){
		can_flood_report_pending = 0;
		if(can_flood_report_frames) printk("CAN     flood 0x%03X %u/s\n", can_flood_report_identifier, can_flood_report_frames);
		else                        printk("CAN     flood over\n");
		W_ErrorTFT.code_block = can_flood_report_frames ? screen1_ERR_on : screen1_ERR_off;   // ERROR yellow while flooded
		if(TFT_CAN_module.screens == &Screen1) tft_print_widget(&TFT_CAN_module, ERROR_TFT);
	}
	if(lost != lost_reported){
		printk("CAN     rx lost %u\n", lost - lost_reported);
		lost_reported = lost;
	}
}

/* ---- Message terminal (key UP on the main screen) ----
 * Shows the printk output kept in the ring buffer (src/terminal.c) in the scroll area of the viewer page,
 * font console8pt, 40 columns. Unlike the CAN frame viewer the process half keeps running: the machine works. */
#define TERMINAL_CHARACTERS_PER_PASS 128   // characters drawn per pass of the interface thread (keys stay responsive)

static uint32_t terminal_read_position;   // next character of the ring buffer to draw
static uint8_t  terminal_new_line_pending; // '\n' received: the next character starts a new bottom line

static void terminal_screen_print_character(uint8_t character){

	struct tft_window* window = &View_can_win;

	if(character == '\n'){ terminal_new_line_pending = 1; return; }
	if(character == '\t') character = ' ';
	if(character < 0x20) return;                      // '\r' and other control characters are not shown

	if(terminal_new_line_pending){
		tft_scroll_line(window);                        // text one line up, cursor to the start of the cleared bottom line
		terminal_new_line_pending = 0;
	}
	tft_terminal_print(window, character);            // a line longer than 40 columns wraps and scrolls by itself
}

static void terminal_screen_enter(void){

	terminal_read_position = terminal_first_line_position();   // everything still in the buffer, from a line start
	terminal_new_line_pending = 0;
}

static void terminal_screen_service(void){

	int character;

	for(uint16_t count = 0; count < TERMINAL_CHARACTERS_PER_PASS; count++){
		character = terminal_read_character(&terminal_read_position);
		if(character < 0) break;
		terminal_screen_print_character((uint8_t)character);
	}
	panel_lock();
	Screen_terminal_keys(&TFT_CAN_module);
	panel_unlock();
}

/* ---- Temperature data timeout ----
 * The PLC sends the temperatures every 500 ms. Without a frame for TEMPERATURE_TIMEOUT_MS the value becomes
 * TEMP_NO_DATA: the thermostat takes it as a fault (heater off) and the screen shows "CAn" instead of the last value,
 * so a lost module is told apart from a thermocouple break ("---"). */
#define TEMPERATURE_TIMEOUT_MS 3000

static uint32_t matrix_temperature_time;
static uint32_t punch_temperature_time;

static void temperature_timeout_check(uint32_t last_frame_time, struct Data_can_msg* message){

	if(*(message->data_msg) == TEMP_NO_DATA) return;
	if(panel_ms() - last_frame_time < TEMPERATURE_TIMEOUT_MS) return;

	*(message->data_msg) = TEMP_NO_DATA;
	*(message->status) = 1;                      // redraw
}

/* The viewer does not process frames: give the module a full timeout after leaving it */
static void temperature_timeout_restart(void){

	matrix_temperature_time = panel_ms();
	punch_temperature_time = matrix_temperature_time;
}

/* ---- Output refresh and heartbeat ----
 * The PLC outputs are commanded only on change. If the PLC resets (watchdog, brown-out during a mains sag) its
 * outputs come up off while the panel still believes the heaters are on, and the machine cools down silently.
 * So the wanted state of every output is sent again once a second; with the value + mask command it is harmless.
 * The heartbeat (0x700 + node, NMT state) lets the PLC switch its outputs off when the panel is gone. */
#define OUTPUTS_REFRESH_PERIOD_MS 1000

static uint32_t outputs_refresh_next_time;
static uint32_t heartbeat_next_time;

static void outputs_state_refresh(void){

	uint32_t now = panel_ms();

	if((int32_t)(now - outputs_refresh_next_time) < 0) return;
	outputs_refresh_next_time = now + OUTPUTS_REFRESH_PERIOD_MS;

	// a busy controller is not retried here: the next refresh is one period away
	CAN_transmit((*(matrix_thermostat.stat) & THERMO_ON_OFF) ? matrix_thermostat.msg_on : matrix_thermostat.msg_off);
	CAN_transmit((*(punch_thermostat.stat) & THERMO_ON_OFF) ? punch_thermostat.msg_on : punch_thermostat.msg_off);
	CAN_transmit((*(push_pnevmocylindr.stat) & RELE_ON) ? push_pnevmocylindr.msg_on : push_pnevmocylindr.msg_off);
}

static void heartbeat_transmit(void){

	CAN_TxMailBox_TypeDef heartbeat;
	uint32_t now = panel_ms();

	if(!Stanok.heartbeat_period_ms) return;             // 0x1017 = 0: heartbeat off
	if((int32_t)(now - heartbeat_next_time) < 0) return;
	heartbeat_next_time = now + Stanok.heartbeat_period_ms;

	heartbeat.TIR  = (heartbroken << 21) | 0x01;   // 0x700 + node address
	heartbeat.TDTR = 1;
	heartbeat.TDLR = NMT_status;                   // 0x05 operational, 0x04 stopped, 0x7F pre-operational
	heartbeat.TDHR = 0;
	CAN_transmit(&heartbeat);
}

/* Temperature field fits into the received data bytes (any start bit and length from the CAN settings) */
static uint8_t frame_covers_mask(uint8_t dlc, const uint64_t* mask){

	if(dlc >= 8) return 1;
	return ((*mask) >> (dlc * 8)) == 0;
}

/* Thermocouple correction (menu "Корекція термопар"), the result stays a valid temperature 0..TEMP_MAX */
static uint32_t temperature_corrected(uint32_t temperature, int16_t correction){

	int32_t corrected = (int32_t)temperature + correction;

	if(corrected < 0) corrected = 0;
	if(corrected > TEMP_MAX) corrected = TEMP_MAX;
	return (uint32_t)corrected;
}

static void panel_sdo_frame(const struct CAN_frame* frame);   // CANopen SDO server, see the object dictionary below
static void panel_sdo_service(void);

/* ---- Process half: CAN frames, thermostats, relay (everything that touches the machine) ----
 * Runs in the `hw` thread (priority above the interface half) and holds panel_lock() for the whole pass.
 * Returns 1 when it did nothing (viewer open: the process is not serviced). */
static uint8_t hw_step(void){

	CAN_TxMailBox_TypeDef 	tx_mailbox;
	struct   CAN_frame can_msg;
	uint64_t can_msg_data,*can_mask;
	uint32_t data32b;

	uint8_t got = 0;

	heartbeat_transmit();                                       // the panel is alive in the viewer too
	nmt_reset_service();

	if(TFT_CAN_module.screens == &Screen_view_can) return 1;   // the viewer reads the frames itself

	// message processing (K_NO_WAIT: panel_lock() is held, waiting here would block the interface half)
	uint8_t received = !zephyr_read_can(&can_msg, K_NO_WAIT);
	if(received){ got = 1; can_flood_frame_count(can_msg.id); }
	can_flood_window_check();
	if(received && !can_msg.ext){                              // extended frames only for the viewer

		  can_msg_data = can_msg.msg[1];
		  can_msg_data <<=32;
		  can_msg_data |=can_msg.msg[0];

		  if(can_msg.id == idRxSDO) panel_sdo_frame(&can_msg);     // SDO request

		  // matrix
		  if(can_msg.id == *(msg_matrix.id_msg)){
			  if(frame_covers_mask(can_msg.dlc, (uint64_t*)msg_matrix.mask_frame)){
				  matrix_temperature_time = panel_ms();
				  can_mask = (uint64_t*)msg_matrix.mask_frame;
				  data32b = (can_msg_data&(*can_mask)) >> *(msg_matrix.bit_offset);

				  if(data32b > TEMP_MAX) data32b = TEMP_FAULT;
				  else data32b = temperature_corrected(data32b, Stanok.correct_temp_matrix);

				  if(*(msg_matrix.data_msg) != data32b){
					  *(msg_matrix.data_msg) = data32b;
					  *(msg_matrix.status) = 1; // visible block matrix
				  };
			   };
		  };
		  // punch
		  if(can_msg.id == *(msg_punch.id_msg)){
			  if(frame_covers_mask(can_msg.dlc, (uint64_t*)msg_punch.mask_frame)){
				  punch_temperature_time = panel_ms();
				  can_mask = (uint64_t*)msg_punch.mask_frame;
				  data32b = (can_msg_data&(*can_mask)) >> *(msg_punch.bit_offset);

				  if(data32b > TEMP_MAX) data32b = TEMP_FAULT;
				  else data32b = temperature_corrected(data32b, Stanok.correct_temp_punch);

				  if(*(msg_punch.data_msg) != data32b){
					  *(msg_punch.data_msg) = data32b;
					  *(msg_punch.status) = 1; // visible block punch
				  };
			   };
		  };
		  // counter
		  if(can_msg.id == *(msg_counter.id_msg)){
			  if(can_msg.dlc){
				  can_mask = (uint64_t*)msg_counter.mask_frame;
				 // *(msg_counter.data_msg) = (can_msg_data&(*can_mask)) >> *(msg_counter.bit_offset);
					input_new &=~PRODUCT_COUNTER;
					input_new |=(can_msg_data&(*can_mask))?PRODUCT_COUNTER:0;
					// \_
					if((input_old & PRODUCT_COUNTER) == 1 &&
					   (input_new & PRODUCT_COUNTER) == 0){
						*(msg_counter.data_msg) += 1;
						if(*(msg_counter.data_msg) == 1000000000) *(msg_counter.data_msg) = 0;
						*(msg_counter.status) = 1; // visible block
					};
						input_old &=~PRODUCT_COUNTER;
						input_old |=(input_new&PRODUCT_COUNTER);
			   };
     	  };
		  // cylindr

		  if(can_msg.id == *(msg_cylindr.id_msg)){
			  if(can_msg.dlc){
				  can_mask = (uint64_t*)msg_cylindr.mask_frame;
				 // *(msg_counter.data_msg) = (can_msg_data&(*can_mask)) >> *(msg_counter.bit_offset);
					input_new &=~CYLINDR;
					input_new |=(can_msg_data&(*can_mask))?CYLINDR:0;
					// \_
					if((input_old&CYLINDR) != (input_new&CYLINDR)){
						*(msg_cylindr.data_msg) = input_new&CYLINDR?0:1;
						*(msg_cylindr.status) = 1;
					};
						input_old &=~CYLINDR;
						input_old |=(input_new&CYLINDR);
			   };
     	  };

		  // button knopka
		  if(can_msg.id == *(msg_button.id_msg)){
			  if(can_msg.dlc){
				  can_mask = (uint64_t*)msg_button.mask_frame;
				 // *(msg_counter.data_msg) = (can_msg_data&(*can_mask)) >> *(msg_counter.bit_offset);
					input_new &=~KNOPKA;
					input_new |=(can_msg_data&(*can_mask))?KNOPKA:0;

					// \_
					if ((input_old & KNOPKA) && !(input_new & KNOPKA)){
						 *(msg_button.data_msg) = 1;
						 *(msg_button.status) = 1;
						 machine_button_accepted = machine_work_allowed();


					// _/
				   }else if (!(input_old & KNOPKA) && (input_new & KNOPKA)){
					   // key_down?

					   // pressed and released while the machine works
					   if(*(msg_button.data_msg) == 1 && machine_button_accepted && machine_work_allowed() &&
						  (*(push_pnevmocylindr.stat)&RELE_ON) == 0)
						   	   *(push_pnevmocylindr.stat) |= RELE_SEND_ON;
						 machine_button_accepted = 0;
						 *(msg_button.data_msg) = 0;
						 *(msg_button.status) = 1;
					}
					input_old &=~KNOPKA;
					input_old |=(input_new&KNOPKA);
			   };
     	  };
	  };

	  if(sendTxPDO1){

	  	 	sendTxPDO1 = 0;
	  	 	//keys_status = 0;
	  	 	tx_mailbox.TIR = (idTxPDO1 <<21)| 0x01; // addr,std0,data0,TXRQ - send the message
	  	 	tx_mailbox.TDTR = 1;// n to send
	  	 	tx_mailbox.TDLR = 0;// d0-d3
	  	 	tx_mailbox.TDHR = 0;// d4-d7

	  	 	if(CAN_transmit(&tx_mailbox))sendTxPDO1 = 1;

	  	  };

	temperature_timeout_check(matrix_temperature_time, &msg_matrix);
	temperature_timeout_check(punch_temperature_time, &msg_punch);

	if(machine_work_allowed()){
		machine_stopped = 0;
		view_can_resume();
		Rele_delay_processing(&push_pnevmocylindr);
		Thermostat_processing(&matrix_thermostat);
		Thermostat_processing(&punch_thermostat);
	}else machine_stop_service();                  // menu, settings, setup mode

	outputs_state_refresh();                       // while stopped it repeats OFF
	return got ? 0 : 1;        // 1 - the queue was empty, the caller may sleep
}

/* ---- Interface half: keys, drawing, viewer ----
 * Returns 1 when the caller may sleep (normal screens), 0 in the viewer (it waits for frames itself). */
void can_state_report(void);      // src/main.c: CAN state changes -> terminal (printed here, not in the interrupt)

/* NMT state changes -> terminal (the NMT frame is taken in the process thread, printed here) */
static void nmt_state_report(void){

	static uint8_t shown_status = NMT_status_Operational;    // the state after power-up
	uint8_t status = NMT_status;

	static uint8_t shown_stopped;
	uint8_t stopped = machine_stopped;

	if(stopped != shown_stopped){
		shown_stopped = stopped;
		printk(stopped ? "MACHINE stopped (menu or setup)\n" : "MACHINE at work\n");
	}
	if(status == shown_status) return;
	shown_status = status;
	if(status == NMT_status_Pre_Operational) printk("NMT     pre-operational (setup)\n");
	else if(status == NMT_status_Operational) printk("NMT     operational (work)\n");
	else if(status == NMT_status_Stopped)     printk("NMT     stopped\n");
}

static void thermostat_modes_draw(void);     // below: heating / cooling icons on the main screen
static void frame_state_update(void);        // below: grey matrix / punch frame without temperature
static uint8_t thermostat_modes_shown[2] = {0xFF, 0xFF};   // matrix, punch: what is drawn, 0xFF - nothing yet

/* The main screen is closed: its link line and the thermostat modes are drawn again on return */
static void main_screen_left(void){

	link_shown = 2;
	thermostat_modes_shown[0] = thermostat_modes_shown[1] = 0xFF;
}

static uint8_t ui_step(void){

	struct   CAN_frame can_msg;

	can_state_report();                               // lowest priority thread: printk never delays the process half
	can_flood_report();
	nmt_state_report();
	panel_sdo_service();                              // SDO "save"/"load" (flash) and the SDO terminal log

	if(TFT_CAN_module.screens != &Screen1) main_screen_left();

	if(TFT_CAN_module.screens == &Screen_view_can){   // viewer: receive a frame, print it, nothing else
		if(!zephyr_read_can(&can_msg, K_MSEC(2))){
			view_can_show(&can_msg);
		}else{
			view_can_idle();                              // no frames: counters and keys
		}
		view_can_service();
		return 0;
	}

	if(TFT_CAN_module.screens == &Screen_terminal){   // terminal: draw new printk text and handle OK
		terminal_screen_service();
		return 1;
	}

	panel_lock();                                     // the key handler changes settings and thermostat state
	TFT_CAN_module.screens->func_keys(&TFT_CAN_module);
	panel_unlock();
	frame_state_update();
	dynamic_build_widgets(&TFT_CAN_module);
	thermostat_modes_draw();
	link_indicator_update();
	return 1;
}

/* thread entry of the process half (Zephyr) */
void panel_hw_loop(void){

	uint8_t frames_in_row = 0;

	for(;;){
		panel_lock();
		uint8_t idle = hw_step();
		panel_unlock();
		panel_alive(PANEL_ALIVE_HW);
		// queue empty (or viewer): sleep; a flood of frames: still let the interface thread run (keys, terminal)
		if(idle || ++frames_in_row >= CAN_FLOOD_FRAMES_IN_ROW){
			frames_in_row = 0;
			panel_idle();
		}
	}
}

int panel_main(void){

	// CAN_FIFOMailBox_TypeDef rx_mailbox;
	CAN_TxMailBox_TypeDef 	tx_mailbox;
	//uint64_t temp;

	// Stanok: defaults and the settings saved in flash are already loaded by panel_early_init()
	init_can_buffer(TFT_CAN_module.msg_can_buffer,RAM_can_frames,MAX_BUFFER_CAN);


	thermostat_init(&matrix_thermostat);
	thermostat_init(&punch_thermostat);

	Rele_delay_init(&push_pnevmocylindr);
	Keyboard_init(TFT_CAN_module.keys_buffer,buffer_keys,sizeof(buffer_keys));

	TFT_CAN_module.init_tft = tft_detect_controller()->init_sequence;   // ID read over RD, or the build-time choice
	init_tft_display (TFT_CAN_module.init_tft);
	tft_fast_clear (TFT_CAN_module.window);
	tft_build_widgets(&TFT_CAN_module);


	 tx_mailbox.TIR = ((0x700 + can_id)<<21)| 0x01; // addr,std0,data0,TXRQ - send the message
	 tx_mailbox.TDTR = 1;// n to send
	 tx_mailbox.TDLR = 0x00;// d0-d3 (0x00 - Boot-up event according to CiA 301)
	 tx_mailbox.TDHR = 0;// d4-d7

	CAN_transmit(&tx_mailbox);




	panel_start_hw();                      // from here on the process half runs in its own thread

  while (1){

	  if(ui_step()) panel_idle();
	  panel_alive(PANEL_ALIVE_UI);

  }

}


/*------------------ Thermostat ---------------*/

void Thermostat_processing(struct Block_Thermostat* temp){

	if(temp == NULL)return;

	if(*(temp->stat)&THERMO_DISABLED){                 // on == off: the thermostat is off, so is its heater
		if((*(temp->stat) & THERMO_ON_OFF) && !CAN_transmit(temp->msg_off))
			*(temp->stat) &= ~THERMO_ON_OFF;           // OFF is in the transmit queue (busy: next pass)
		return;
	}

	uint16_t on = *(temp->on_temp),
			 off = *(temp->off_temp),
			 current = *(temp->current_temp);

	if(current > TEMP_MAX){                             // <-- no data / thermocouple break
		if(!(*(temp->stat) & THERMO_FAULT)){            // <-- first pass in the fault state
			if(CAN_transmit(temp->msg_off)) return;     // <-- OFF unconditionally, once
			*(temp->stat) |= THERMO_FAULT;              // <-- OFF sent
			*(temp->stat) &= ~THERMO_ON_OFF;            // <-- the relay is considered off
		}
		return;                                         // <-- do not send ON during a fault
	}
	*(temp->stat) &= ~THERMO_FAULT;                     // <-- data is normal: flag cleared


	if(*(temp->stat) & THERMO_HOT_COOL){

		//heating mode
		if(current < on ){
			if((*(temp->stat)) & THERMO_ON_OFF) return; // on? -ok
			if(CAN_transmit(temp->msg_on)) return; // no send message;
			*(temp->stat)|= THERMO_ON_OFF;

		}else if (current >= off){
			if((*(temp->stat)& THERMO_ON_OFF) == 0) return; // off? -ok
	  	 	if(CAN_transmit(temp->msg_off)) return; // no send message;
	  	 	*(temp->stat)&= ~THERMO_ON_OFF;
	    };
	}else{

		//cooling mode
		if(current >=on){
			if(*(temp->stat) & THERMO_ON_OFF) return; // on? -ok
			if(CAN_transmit(temp->msg_on)) return; // no send message;
			*(temp->stat)|= THERMO_ON_OFF;

		}else if (current < off){
			if((*(temp->stat)& THERMO_ON_OFF) == 0) return; // off? -ok
	  	 	if(CAN_transmit(temp->msg_off)) return; // no send message;
	  	 	*(temp->stat)&= ~THERMO_ON_OFF;
		};
	}
};

void thermostat_init(struct Block_Thermostat* temp){

	if(!temp)return;

	tft_convert_data_to_char(temp->text_on,*(temp->on_temp),temp->n_symvol);
	tft_convert_data_to_char(temp->text_off,*(temp->off_temp),temp->n_symvol);

	if (*(temp->on_temp) < *(temp->off_temp)){
		*(temp->stat)|=THERMO_HOT_COOL;  // hot
		*(temp->stat)&=~THERMO_DISABLED;

	}else if(*(temp->on_temp) > *(temp->off_temp)){
		*(temp->stat)&=~(THERMO_HOT_COOL|THERMO_DISABLED); // cool

	}else *(temp->stat)|=THERMO_DISABLED;
};
/*---------------- Rele delays ---------------*/
// pause rele
void Rele_delay_processing(struct Rele_Delay* rele){

	if(!rele) return;

	if(*(rele->stat) & RELE_SEND_OFF){
		if(CAN_transmit(rele->msg_off)) return ;
		*(rele->stat) &= ~(RELE_SEND_OFF|RELE_ON);
	};

	if(*(rele->stat) & RELE_SEND_ON){
		if(*(rele->time_100ms) == 0){            // time 0 - the relay is not switched on
			*(rele->stat) &= ~RELE_SEND_ON;
			return;
		}
		if(CAN_transmit(rele->msg_on)) return;
		*(rele->stat) &= ~RELE_SEND_ON;
		*(rele->stat) |=  RELE_ON;
		relay_delay = *(rele->time_100ms); // timer7 ON
	};
}
void Rele_delay_init(struct Rele_Delay* rele){

	relay_delay = 0;
	*(rele->stat) &= ~(RELE_ON | RELE_SEND_ON | RELE_SEND_OFF);

};

void panel_relay_tick(void){

	if(relay_delay){
		relay_delay--;
		if(!relay_delay){
			*(push_pnevmocylindr.stat) |= RELE_SEND_OFF;
		};
	};
};


/*------------------ TIMERS -------------------*/





// ------------------- KEYS ----------------------//

#define KEY_DOWN 0x01
#define KEY_OK	 0x02
#define KEY_UP	 0x04

void Keyboard_init(struct KEY_buffer* key,uint8_t* buf,uint8_t size){

	key->r_keys = buf;
	key->w_keys = buf;
	key->begin_buf = buf;
	key->end_buf = buf + size;

};


/* Keys are sampled every 5 ms into a shift register per key (1 = released, the keys are active low).
 * Debounced state: 4 samples (20 ms, as in the original firmware) pressed in a row = pressed, then 4 samples released
 * in a row = the press is reported. Contact bounce between them (usually on release, 1..10 ms) is ignored; a tap
 * under 20 ms is not a press.
 * UP and DOWN also repeat while held: after 400 ms every 100 ms, after 2 s with KEY_FAST (bigger step in editors);
 * the release that ends a repeat is not reported again. */
#define KEY_FAST                0x08   // added to KEY_UP / KEY_DOWN when the key is held longer than 2 s
#define KEY_STABLE_MASK         0x0F   // the last 4 samples of 5 ms: 20 ms of a stable level
#define KEY_REPEAT_DELAY_TICKS  80     // 5 ms ticks: 400 ms before the first repeat
#define KEY_REPEAT_PERIOD_TICKS 20     // then every 100 ms
#define KEY_FAST_TICKS          400    // 2 s

static uint16_t key_hold_ticks[3];
static uint8_t  key_repeated[3];
static uint8_t  key_stable_pressed[3];   // debounced state of each key

static uint8_t key_sample(uint8_t pin, uint16_t gpio, uint8_t key_code, uint8_t repeat_allowed){

	tft_keys[pin] <<= 1;
	tft_keys[pin] |= (gpio >> pin) & 1;

	uint8_t last_samples = tft_keys[pin] & KEY_STABLE_MASK;   // the last 4 samples (20 ms)

	if(last_samples == 0x00) key_stable_pressed[pin] = 1;                       // 20 ms pressed: the press is real
	else if(last_samples == KEY_STABLE_MASK && key_stable_pressed[pin]){        // 20 ms released after a press
		uint8_t repeated = key_repeated[pin];
		key_stable_pressed[pin] = 0;
		key_repeated[pin] = 0;
		key_hold_ticks[pin] = 0;
		return repeated ? 0 : key_code;                  // a repeat already reported this press
	}
	if(!repeat_allowed || last_samples != 0x00){         // not held
		key_hold_ticks[pin] = 0;
		return 0;
	}
	key_hold_ticks[pin]++;
	if(key_hold_ticks[pin] < KEY_REPEAT_DELAY_TICKS) return 0;
	if((key_hold_ticks[pin] - KEY_REPEAT_DELAY_TICKS) % KEY_REPEAT_PERIOD_TICKS) return 0;
	if(key_hold_ticks[pin] > KEY_FAST_TICKS) key_hold_ticks[pin] = KEY_FAST_TICKS;   // no overflow, stays fast
	key_repeated[pin] = 1;
	return key_code | ((key_hold_ticks[pin] >= KEY_FAST_TICKS) ? KEY_FAST : 0);
}

void panel_keys_tick(void){

	uint16_t gpio = GPIOB->IDR&(tft_key_up|tft_key_down|tft_key_ok); //  key (b0..2)
	uint8_t keys_status = 0;

	keys_status |= key_sample(pin_key_down, gpio, KEY_DOWN, 1);
	keys_status |= key_sample(pin_key_ok,   gpio, KEY_OK,   0);
	keys_status |= key_sample(pin_key_up,   gpio, KEY_UP,   1);

	if(keys_status) write_keys_buffer(TFT_CAN_module.keys_buffer,keys_status);

};

/* Receive all bus frames while the terminal is active; the implementation is in src/main.c (CAN filters). */
void panel_view_can(uint8_t on);

void Screen1_keys(struct TFT_panel* tft){

	uint8_t key = read_keys_buffer(tft->keys_buffer);
	if(!key)return;//0 - null/ key;

	if(key&KEY_OK){

		tft->screens = tft->screens->next;
		TFT_CAN_module.window = &Screen_gwin;
		tft_fast_clear (TFT_CAN_module.window);
		tft_build_widgets(&TFT_CAN_module);

	}else if(key&KEY_DOWN){                         // enter the terminal of received CAN frames

		tft->screens = &Screen_view_can;
		TFT_CAN_module.window = &View_can_full_win;
		tft_fast_clear (TFT_CAN_module.window);
		tft_build_widgets(&TFT_CAN_module);         // title, hint, fSCROLL_ON
		view_can_machine_off();                      // switch off the heaters and the relay (once), the process is not serviced
		panel_view_can(1);                           // receive all bus frames
		view_can_enter();                            // reset the N and L counters

	}else if(key&KEY_UP){                           // message terminal (printk); the machine keeps running

		tft->screens = &Screen_terminal;
		TFT_CAN_module.window = &View_can_full_win;
		tft_fast_clear (TFT_CAN_module.window);
		tft_build_widgets(&TFT_CAN_module);         // title, hint, fSCROLL_ON
		terminal_screen_enter();

	};


};

void Screen_view_can_keys(struct TFT_panel* tft){

	uint8_t key = read_keys_buffer(tft->keys_buffer);
	if(!key)return;//0 - null/ key;

	if(key&KEY_OK){

		view_off_pending = 0;                            // if the OFF commands have not been sent yet - they are not needed
		view_on_pending  = view_was_on;                  // switch back on the heaters that were on before entering (see view_can_resume)
		temperature_timeout_restart();                   // frames were not processed while the viewer was open
		tft_print_widget(tft, VIEW_CAN_SCROLL_OFF_WIDGET);   // switch scrolling off (widget)
		panel_view_can(0);                                // restore the normal filters
		tft->screens = tft->screens->next;               // Screen1
		TFT_CAN_module.window = &Screen1_win;
		tft_fast_clear (TFT_CAN_module.window);
		tft_build_widgets(&TFT_CAN_module);

	};
};

void Screen_terminal_keys(struct TFT_panel* tft){

	uint8_t key = read_keys_buffer(tft->keys_buffer);
	if(!key)return;//0 - null/ key;

	if(key&KEY_OK){

		tft_print_widget(tft, TERMINAL_SCROLL_OFF_WIDGET);   // switch scrolling off (widget)
		tft->screens = tft->screens->next;                   // Screen1
		TFT_CAN_module.window = &Screen1_win;
		tft_fast_clear (TFT_CAN_module.window);
		tft_build_widgets(&TFT_CAN_module);

	};
};

/* ---- Settings screens: "Налаштований режим", "Корекція термопар", "CAN панелі" ----
 * One engine for all three: a table of fields (label, value, limits, step, format). Rows: title 0, the fields from
 * first_row, "Назад" one row below the last field, the hint at row 19. UP/DOWN choose a row, OK starts editing
 * (the row turns red), UP/DOWN change the value (held: repeat, after 2 s fast_step), OK ends editing.
 * "Назад" calls leave() (apply the values) and returns to the menu. Values are edited as int32_t copies;
 * NVS storage is the next step. */
enum settings_value_format{
	SETTINGS_FORMAT_DECIMAL,           // "  200"
	SETTINGS_FORMAT_SIGNED,            // "   +5", "  -12"
	SETTINGS_FORMAT_TENTHS,            // "  3.5"  (value in tenths)
	SETTINGS_FORMAT_HEX,               // "0x183"
	SETTINGS_FORMAT_BITRATE,           // "  500" / " 1000" (value 0 / 1)
	SETTINGS_FORMAT_SDO_ACCESS,        // "вимк." / " чит." / "повн." (value 0 / 1 / 2)
};

struct settings_field_description{
	const uint8_t* label;              // 13 characters
	int32_t*       value;
	int32_t        minimum;
	int32_t        maximum;
	uint16_t       fast_step;          // step while the key is held longer than 2 s
	uint8_t        format;             // enum settings_value_format
	const uint8_t* label_english;      // 13 characters, shown with the English interface
};

struct settings_screen_description{
	const struct tft_screen*                 screen;     // title widget
	const struct settings_field_description* fields;
	uint8_t                                  field_count;
	uint8_t                                  first_row;
	void (*leave)(void);                                 // apply the edited values
	void (*draw_extra)(void);                            // optional: drawn on opening and after every change of a value
};

#define SETTINGS_HINT_ROW  19
#define SETTINGS_COLUMNS   20

static const struct settings_screen_description* settings_active;
static uint8_t settings_cursor;        // 0..field_count ("Назад" = field_count)
static uint8_t settings_editing;       // 1 - UP/DOWN change the value under the cursor
static int32_t settings_value_before_edit;   // value when OK started editing (for the terminal log)
static uint8_t settings_unsaved_changes;     // a value changed since the last "Зберегти та вийти"

/* Interface language (menu "Мова / Language", SDO 0x2041): 0 - Ukrainian, 1 - English, kept in Stanok.language */
#define LANGUAGE_UKRAINIAN 0
#define LANGUAGE_ENGLISH   1
static uint8_t interface_language;     // the language in use (language_apply)

static const uint8_t settings_text_back[2][6]    = { {' ',Н,а,з,а,д}, {' ','B','a','c','k',' '} };
static const uint8_t settings_hint_select[2][13] = { {' ','O','K',' ','-',' ',з,м,'i',н,и,т,и},
						     {' ','O','K',' ','-',' ','e','d','i','t',' ',' ',' '} };
static const uint8_t settings_hint_edit[2][17]   = { {' ','+','/','-',' ',' ','O','K',' ','-',' ',г,о,т,о,в,о},
						     {' ','+','/','-',' ',' ','O','K',' ','-',' ','d','o','n','e',' ',' '} };

static const uint8_t* settings_field_label(const struct settings_field_description* field){
	return (interface_language == LANGUAGE_ENGLISH && field->label_english) ? field->label_english : field->label;
}

/* Texts of the widgets in both languages (ui/tft_widgets.h): language_apply() points every widget at its text.
 * The widgets are in RAM, the texts stay in flash. */
struct language_widget_text{
	struct tft_widget* widget;
	const uint8_t*     text[2];        // [LANGUAGE_UKRAINIAN], [LANGUAGE_ENGLISH]
};

static const struct language_widget_text language_widget_texts[]={
	{ &w_product_counter,       { Pr_Counter_code_block,      Pr_Counter_code_block_english } },
	{ &w_info_block,            { info_code_block,            info_code_block_english } },
	{ &w_widget_menu0,          { screen1_menu_code,          screen1_menu_code_english } },
	{ &w_gmenu,                 { MENU_general,               MENU_general_english } },
	{ &w_strD200,               { MENU_strD200,               MENU_strD200_english } },
	{ &w_strD275,               { MENU_strD275,               MENU_strD275_english } },
	{ &w_strD300,               { MENU_strD300,               MENU_strD300_english } },
	{ &w_strD370,               { MENU_strD370,               MENU_strD370_english } },
	{ &w_strR220,               { MENU_strR220,               MENU_strR220_english } },
	{ &w_str200x140,            { MENU_str200X140,            MENU_str200X140_english } },
	{ &w_strManual,             { MENU_manual,                MENU_manual_english } },
	{ &w_settings_manual,       { MENU_settings_manual,       MENU_settings_manual_english } },
	{ &w_settings_thermocouple, { MENU_settings_thermocouple, MENU_settings_thermocouple_english } },
	{ &w_settings_can,          { MENU_settings_can,          MENU_settings_can_english } },
	{ &w_settings_can_outputs,  { MENU_settings_can_outputs,  MENU_settings_can_outputs_english } },
	{ &w_language,              { MENU_language,              MENU_language_english } },
	{ &w_save_exit,             { MENU_save_exit,             MENU_save_exit_english } },
	{ &w_exit,                  { MENU_exit,                  MENU_exit_english } },
	{ &w_view_can_page,         { screen_view_can_page,       screen_view_can_page_english } },
	{ &w_terminal_page,         { screen_terminal_page,       screen_terminal_page_english } },
	{ &w_manual_page,           { screen_manual_page,         screen_manual_page_english } },
	{ &w_correction_page,       { screen_correction_page,     screen_correction_page_english } },
	{ &w_can_settings_page,     { screen_can_settings_page,   screen_can_settings_page_english } },
	{ &w_can_outputs_page,      { screen_can_outputs_page,    screen_can_outputs_page_english } },
};

/* ---- Matrix and punch frames: grey while there is no temperature ----
 * Thermocouple break ("---") or no frames from the module ("CAn"): the thermostat has already switched its heater off
 * (Thermostat_processing); the frame, the on/off lines and the digits turn grey so the field reads as "not working".
 * The frames are chosen here by language and state; the interface thread redraws them when the state changes. */
static const uint8_t* const matrix_frame_blocks[2][2] = { { Matrix_code_block, Matrix_code_block_grey },
							   { Matrix_code_block_english, Matrix_code_block_english_grey } };
static const uint8_t* const punch_frame_blocks[2][2]  = { { Punch_code_block, Punch_code_block_grey },
							   { Punch_code_block_english, Punch_code_block_english_grey } };
static uint8_t frame_grey[2];          // matrix, punch: the state the frames are chosen for

static void frame_state_select(void){

	w_matrix.code_block = matrix_frame_blocks[interface_language][frame_grey[0]];
	w_punch.code_block  = punch_frame_blocks[interface_language][frame_grey[1]];
	win_matrix_temp.color_font = frame_grey[0] ? color_GRAY : color_WHITE;
	Win_punch_temp.color_font  = frame_grey[1] ? color_GRAY : color_WHITE;
}

static void language_apply(void){

	interface_language = (Stanok.language == LANGUAGE_ENGLISH) ? LANGUAGE_ENGLISH : LANGUAGE_UKRAINIAN;
	for(uint16_t number = 0; number < sizeof(language_widget_texts)/sizeof(language_widget_texts[0]); number++){
		language_widget_texts[number].widget->code_block = language_widget_texts[number].text[interface_language];
	}
	frame_state_select();              // matrix and punch frames: language and grey
}

/* ---- Settings for the next start ----
 * The next_start_* variables are what "save" writes to flash. They start as a copy of the working settings; the menu
 * changes the working settings and the same values here, SDO changes only these. So a value written over SDO works only
 * after "save" (0x1010) and a reset of the node, never under the running panel. */
static uint8_t next_start_changed_by_sdo;      // for the terminal line after saving
static int32_t next_start_language;
static int32_t next_start_heartbeat_period;

/* Print a whole row of 20 characters (shorter text is padded with spaces) on the given background */
static void settings_screen_print_row(uint8_t row, const uint8_t* text, uint8_t length, uint16_t background){

	struct tft_window* window = &Screen_settings_win;

	window->color_background = background;
	window->cursor_x = 0;
	window->cursor_y = row;
	for(uint8_t column = 0; column < SETTINGS_COLUMNS; column++){
		tft_terminal_print(window, column < length ? text[column] : ' ');
	}
	window->color_background = SETTINGS_SCREEN_BACKGROUND;
}

/* Value into 5 characters, right aligned */
static void settings_value_text(uint8_t* text, int32_t value, uint8_t format){

	static const uint8_t hex_digits[] = "0123456789ABCDEF";
	uint32_t magnitude = (value < 0) ? (uint32_t)(-value) : (uint32_t)value;
	uint8_t  index = 4;

	for(uint8_t position = 0; position < 5; position++) text[position] = ' ';

	switch(format){
	case SETTINGS_FORMAT_HEX:                                   // 11-bit identifiers: three digits
		text[0] = '0'; text[1] = 'x';
		text[2] = hex_digits[(magnitude >> 8) & 0xF];
		text[3] = hex_digits[(magnitude >> 4) & 0xF];
		text[4] = hex_digits[magnitude & 0xF];
		return;
	case SETTINGS_FORMAT_SDO_ACCESS:{
		static const uint8_t access_text[2][3][5] = { { {в,и,м,к,'.'}, {' ',ч,и,т,'.'}, {п,о,в,н,'.'} },
							       { {' ',' ','o','f','f'}, {' ','r','e','a','d'}, {' ','f','u','l','l'} } };
		memcpy(text, access_text[interface_language][(magnitude <= 2) ? magnitude : 0], 5);
		return;
	}
	case SETTINGS_FORMAT_BITRATE:
		magnitude = value ? 1000 : 500;
		break;
	case SETTINGS_FORMAT_TENTHS:
		text[index--] = '0' + magnitude % 10;
		text[index--] = '.';
		magnitude /= 10;
		break;
	default:
		break;
	}
	do{ text[index--] = '0' + magnitude % 10; magnitude /= 10; }while(magnitude && index);
	if(format == SETTINGS_FORMAT_SIGNED && value != 0) text[index] = (value < 0) ? '-' : '+';
}

/* Terminal log of a changed value: "MENU    Матриця вкл.   200 -> 210" (labels use the font codes of both fonts) */
static void settings_log_change(const struct settings_field_description* field, int32_t old_value, int32_t new_value){

	uint8_t label[14];
	uint8_t old_text[6], new_text[6];
	uint8_t length = 13;

	memcpy(label, settings_field_label(field), 13);
	while(length && label[length - 1] == ' ') length--;      // no trailing spaces
	label[length] = 0;
	settings_value_text(old_text, old_value, field->format); old_text[5] = 0;
	settings_value_text(new_text, new_value, field->format); new_text[5] = 0;
	printk("MENU    %s %s -> %s\n", (char*)label, (char*)old_text, (char*)new_text);
	settings_unsaved_changes = 1;
}

static uint8_t settings_back_row(void){ return settings_active->first_row + settings_active->field_count + 1; }

static void settings_screen_draw_item(uint8_t item){

	uint8_t  line[SETTINGS_COLUMNS];
	uint16_t background = SETTINGS_SCREEN_BACKGROUND;

	if(item == settings_cursor) background = settings_editing ? color_MAROON : color_BLUE;

	if(item == settings_active->field_count){
		settings_screen_print_row(settings_back_row(), settings_text_back[interface_language], sizeof(settings_text_back[0]), background);
		return;
	}
	const struct settings_field_description* field = &settings_active->fields[item];
	line[0] = ' ';
	memcpy(line + 1, settings_field_label(field), 13);
	line[14] = ' ';
	settings_value_text(line + 15, *(field->value), field->format);
	settings_screen_print_row(settings_active->first_row + item, line, SETTINGS_COLUMNS, background);
}

static void settings_screen_draw_hint(void){

	if(settings_editing) settings_screen_print_row(SETTINGS_HINT_ROW, settings_hint_edit[interface_language], sizeof(settings_hint_edit[0]), 0x0400);
	else                 settings_screen_print_row(SETTINGS_HINT_ROW, settings_hint_select[interface_language], sizeof(settings_hint_select[0]), 0x0400);
}

static void settings_screen_open(struct TFT_panel* panel, const struct settings_screen_description* description){

	settings_active = description;
	panel->screens = description->screen;
	TFT_CAN_module.window = &Screen_settings_win;
	tft_fast_clear (TFT_CAN_module.window);
	tft_build_widgets(&TFT_CAN_module);          // title
	settings_cursor = 0;
	settings_editing = 0;
	for(uint8_t item = 0; item <= description->field_count; item++) settings_screen_draw_item(item);
	settings_screen_draw_hint();
	if(description->draw_extra) description->draw_extra();
}

void Screen_settings_keys(struct TFT_panel* tft){

	uint8_t key = read_keys_buffer(tft->keys_buffer);
	if(!key || !settings_active) return;

	if(settings_editing){
		const struct settings_field_description* field = &settings_active->fields[settings_cursor];
		int32_t value = *(field->value);
		int32_t step  = (key & KEY_FAST) ? field->fast_step : 1;

		if(key & KEY_OK){
			settings_editing = 0;
			settings_screen_draw_hint();
			if(value != settings_value_before_edit) settings_log_change(field, settings_value_before_edit, value);
		}else if(key & KEY_UP){
			value = (value + step > field->maximum) ? field->maximum : value + step;
		}else if(key & KEY_DOWN){
			value = (value - step < field->minimum) ? field->minimum : value - step;
		}
		*(field->value) = value;
		settings_screen_draw_item(settings_cursor);
		if(settings_active->draw_extra) settings_active->draw_extra();
		return;
	}

	uint8_t previous = settings_cursor;

	if(key & KEY_OK){
		if(settings_cursor == settings_active->field_count){            // "Назад"
			if(settings_active->leave) settings_active->leave();
			settings_active = NULL;
			tft->screens = &Screen_gm;
			TFT_CAN_module.window = &Screen_gwin;
			tft_fast_clear (TFT_CAN_module.window);
			tft_build_widgets(&TFT_CAN_module);
			return;
		}
		settings_editing = 1;
		settings_value_before_edit = *(settings_active->fields[settings_cursor].value);
		settings_screen_draw_item(settings_cursor);
		settings_screen_draw_hint();
		return;
	}
	if((key & KEY_UP) && settings_cursor > 0) settings_cursor--;
	if((key & KEY_DOWN) && settings_cursor < settings_active->field_count) settings_cursor++;
	if(settings_cursor != previous){
		settings_screen_draw_item(previous);
		settings_screen_draw_item(settings_cursor);
	}
}

/* --- 1. Programs (slots): 0..5 plates, 6 "Налаштований" (edited here). Defaults in slot_panel.h --- */
static struct plate_slot slot_settings[SLOT_TOTAL];           // values in use, saved to flash (NVS)
static uint8_t active_program;         // MENU_D200..MENU_MANUAL chosen in the menu, 0 - none since start

#define PROGRAM_NONE 0xFF              // SDO 0x2010: no program chosen
static struct plate_slot next_start_slots[SLOT_TOTAL];
static int32_t next_start_program;     // slot 0..6 or PROGRAM_NONE
static struct plate_slot manual_mode_before;   // slot 6 when its screen was opened

#define manual_mode (slot_settings[SLOT_MANUAL])

static const uint8_t manual_label_matrix_on[]  = {М,а,т,р,и,ц,я,' ',в,к,л,'.',' '};
static const uint8_t manual_label_matrix_on_english[] = {'M','a','t','r','i','x',' ','o','n',' ',' ',' ',' '};
static const uint8_t manual_label_matrix_off[] = {М,а,т,р,и,ц,я,' ',в,и,к,л,'.'};
static const uint8_t manual_label_matrix_off_english[] = {'M','a','t','r','i','x',' ','o','f','f',' ',' ',' '};
static const uint8_t manual_label_punch_on[]   = {П,у,а,н,с,о,н,' ',в,к,л,'.',' '};
static const uint8_t manual_label_punch_on_english[] = {'P','u','n','c','h',' ','o','n',' ',' ',' ',' ',' '};
static const uint8_t manual_label_punch_off[]  = {П,у,а,н,с,о,н,' ',в,и,к,л,'.'};
static const uint8_t manual_label_punch_off_english[] = {'P','u','n','c','h',' ','o','f','f',' ',' ',' ',' '};
static const uint8_t manual_label_relay[]      = {З,а,т,р,и,м,к,а,',',' ',с,' ',' '};
static const uint8_t manual_label_relay_english[] = {'D','e','l','a','y',',',' ','s',' ',' ',' ',' ',' '};

static const struct settings_field_description manual_fields[]={
	{ manual_label_matrix_on,  &manual_mode.matrix_on_temperature,  0, TEMP_MAX, 10, SETTINGS_FORMAT_DECIMAL, manual_label_matrix_on_english },
	{ manual_label_matrix_off, &manual_mode.matrix_off_temperature, 0, TEMP_MAX, 10, SETTINGS_FORMAT_DECIMAL, manual_label_matrix_off_english },
	{ manual_label_punch_on,   &manual_mode.punch_on_temperature,   0, TEMP_MAX, 10, SETTINGS_FORMAT_DECIMAL, manual_label_punch_on_english },
	{ manual_label_punch_off,  &manual_mode.punch_off_temperature,  0, TEMP_MAX, 10, SETTINGS_FORMAT_DECIMAL, manual_label_punch_off_english },
	{ manual_label_relay,      &manual_mode.relay_delay,            1, 600, 10, SETTINGS_FORMAT_TENTHS, manual_label_relay_english  },   // 0.1 .. 60.0 s
};

/* ---- Mode of a thermostat ----
 * The thresholds choose it: on < off heating, on > off cooling, equal - switched off (the same rule as thermostat_init).
 * It is shown to the operator so that swapped thresholds are seen at once: an icon in the top left corner of the
 * temperature field on the main screen (heater plate / snowflake; coloured while the output is on, grey while it is off,
 * none when switched off), on the screen "Налаштований режим" while the thresholds are edited, and in the terminal. */
enum thermostat_mode{ THERMOSTAT_OFF, THERMOSTAT_HEATING, THERMOSTAT_COOLING };

static const uint8_t thermostat_mode_text[2][3][10] = {
	{ {' ',В,и,м,к,н,е,н,о,' '}, {' ',' ',Н,а,г,р,'i',в,' ',' '}, {' ',О,х,о,л,о,д,ж,'.',' '} },
	{ {' ',' ',' ','O','f','f',' ',' ',' ',' '}, {' ',' ','H','e','a','t','i','n','g',' '}, {' ',' ','C','o','o','l','i','n','g',' '} } };

static uint8_t thermostat_mode_of(int32_t on_temperature, int32_t off_temperature){

	if(on_temperature == off_temperature) return THERMOSTAT_OFF;
	return (on_temperature < off_temperature) ? THERMOSTAT_HEATING : THERMOSTAT_COOLING;
}

static void thermostat_mode_print(const char* name, const struct Block_Thermostat* thermostat){

	static const char* const mode_name[] = { "off", "heating", "cooling" };
	printk("THERMO  %s: %s\n", name, mode_name[thermostat_mode_of(*thermostat->on_temp, *thermostat->off_temp)]);
}

/* Main screen: the icon is two cells of console18pt (32x24, codes 0x80..0x83 in fonts.h) in its own small window:
 * centred in the free space between the frame line and the digits, and vertically on the middle of the
 * digits (number32pt, 50 lines high); the frame itself is not touched */
#define THERMOSTAT_ICON_HEATING  0x80     // 0x80, 0x81: heater plate with heat waves
#define THERMOSTAT_ICON_COOLING  0x82     // 0x82, 0x83: snowflake
#define THERMOSTAT_ICON_FLAME    0x84     // 0x84, 0x85: flame (in the font, not used yet)
#define THERMOSTAT_ICON_X        140      // frame line x = 131, digits from x = 182: the 24 px picture (x0 + 4) in the middle

static struct tft_window thermostat_icon_window={
	.image_x0 = THERMOSTAT_ICON_X, .image_x1 = THERMOSTAT_ICON_X + 31,
	.color_background = color_BLACK,
	.font = console18pt,
};

/* "°C" in the top right corner of the temperature field: right of the digits (they end at x = 272), left of the
 * frame line (x = 316), level with the top of the digits; the same characters as in the on/off lines */
#define TEMPERATURE_UNIT_X       282

static struct tft_window temperature_unit_window={
	.image_x0 = TEMPERATURE_UNIT_X, .image_x1 = TEMPERATURE_UNIT_X + 31,
	.color_font = color_SILVER,
	.color_background = color_BLACK,
	.font = console18pt,
};

static void temperature_unit_draw(const struct tft_window* digits){

	struct tft_window* window = &temperature_unit_window;

	window->image_y0 = digits->image_y0;
	window->image_y1 = window->image_y0 + console18pt[1] - 1;
	window->cursor_x = 0;
	window->cursor_y = 0;
	tft_terminal_print(window, 0xAD);              // '°'
	tft_terminal_print(window, 0xD1);              // 'C'
}

static void thermostat_mode_draw(const struct Block_Thermostat* thermostat, const struct tft_window* digits, uint8_t* shown){

	struct tft_window* window = &thermostat_icon_window;
	uint8_t  mode = thermostat_mode_of(*thermostat->on_temp, *thermostat->off_temp);
	uint8_t  output_on = (*thermostat->stat & THERMO_ON_OFF) ? 1 : 0;
	uint8_t  state = (mode << 1) | output_on;
	uint8_t  first_cell = (mode == THERMOSTAT_HEATING) ? THERMOSTAT_ICON_HEATING :
			      (mode == THERMOSTAT_COOLING) ? THERMOSTAT_ICON_COOLING : ' ';
	if(state == *shown) return;
	if(*shown == 0xFF) temperature_unit_draw(digits);   // the main screen was just built
	*shown = state;

	window->image_y0 = digits->image_y0 + (digits->font[1] - console18pt[1]) / 2;   // middle of the digits
	window->image_y1 = window->image_y0 + console18pt[1] - 1;
	window->color_font = !output_on ? color_GRAY : (mode == THERMOSTAT_HEATING) ? color_RED : color_AQUA;
	window->cursor_x = 0;
	window->cursor_y = 0;
	tft_terminal_print(window, first_cell);
	tft_terminal_print(window, (first_cell == ' ') ? ' ' : first_cell + 1);
}

/* Interface thread, every pass: a field that lost (or got back) its temperature is drawn again in the new colours */
static void frame_state_update(void){

	uint8_t grey[2] = { *(msg_matrix.data_msg) > TEMP_MAX, *(msg_punch.data_msg) > TEMP_MAX };   // "---" or "CAn"

	if(grey[0] == frame_grey[0] && grey[1] == frame_grey[1]) return;
	frame_grey[0] = grey[0];
	frame_grey[1] = grey[1];
	frame_state_select();
	if(TFT_CAN_module.screens != &Screen1) return;     // the other screens build Screen1 again on return

	tft_print_widget(&TFT_CAN_module, MATRIX_BUILD);   // frame, title, on/off lines
	tft_print_widget(&TFT_CAN_module, PUNCH_BUILD);
	tft_print_widget(&TFT_CAN_module, MATRIX_TEMPERATURE);   // digits in the new colour
	tft_print_widget(&TFT_CAN_module, PUNCH_TEMPERATURE);
	thermostat_modes_shown[0] = thermostat_modes_shown[1] = 0xFF;   // icon and "°C" again (the frame sides touch them)
}

static void thermostat_modes_draw(void){

	if(TFT_CAN_module.screens != &Screen1) return;
	thermostat_mode_draw(&matrix_thermostat, &win_matrix_temp, &thermostat_modes_shown[0]);
	thermostat_mode_draw(&punch_thermostat,  &Win_punch_temp,  &thermostat_modes_shown[1]);
}

/* Slot values -> thermostats and relay (at start-up, program chosen in the menu, the edited active slot) */
static void slot_apply(uint8_t slot){

	const struct plate_slot* values = &slot_settings[slot];

	*matrix_thermostat.on_temp   = values->matrix_on_temperature;
	*matrix_thermostat.off_temp  = values->matrix_off_temperature;
	*punch_thermostat.on_temp    = values->punch_on_temperature;
	*punch_thermostat.off_temp   = values->punch_off_temperature;
	*push_pnevmocylindr.time_100ms = values->relay_delay;
	thermostat_init(&matrix_thermostat);
	thermostat_init(&punch_thermostat);
	thermostat_mode_print("matrix", &matrix_thermostat);
	thermostat_mode_print("punch",  &punch_thermostat);
}

/* leaving the screen: when the custom mode is the active program, its new values are used when the menu is left */
static void manual_mode_leave(void){

	if(memcmp(&manual_mode_before, &manual_mode, sizeof(manual_mode_before)) == 0) return;   // nothing changed
	next_start_slots[SLOT_MANUAL] = manual_mode;
	if(active_program == MENU_MANUAL) slot_apply(SLOT_MANUAL);
}

/* Screen "Налаштований режим": what the edited thresholds mean, rows 11 and 12 */
static void manual_mode_draw_modes(void){

	static const uint8_t name[2][2][10] = { { {' ',М,а,т,р,и,ц,я,':',' '}, {' ',П,у,а,н,с,о,н,':',' '} },
						{ {' ','M','a','t','r','i','x',':',' ',' '}, {' ','P','u','n','c','h',':',' ',' ',' '} } };
	const uint8_t mode[2] = { thermostat_mode_of(manual_mode.matrix_on_temperature, manual_mode.matrix_off_temperature),
				  thermostat_mode_of(manual_mode.punch_on_temperature,  manual_mode.punch_off_temperature) };
	uint8_t line[SETTINGS_COLUMNS];

	for(uint8_t number = 0; number < 2; number++){
		memcpy(line, name[interface_language][number], 10);
		memcpy(line + 10, thermostat_mode_text[interface_language][mode[number]], 10);
		settings_screen_print_row(11 + number, line, SETTINGS_COLUMNS,
				(mode[number] == THERMOSTAT_HEATING) ? color_RED : (mode[number] == THERMOSTAT_COOLING) ? color_BLUE : color_GRAY);
	}
}

static const struct settings_screen_description manual_settings={
	.screen = &Screen_manual, .fields = manual_fields,
	.field_count = sizeof(manual_fields)/sizeof(manual_fields[0]), .first_row = 2, .leave = manual_mode_leave,
	.draw_extra = manual_mode_draw_modes,
};

/* --- 2. Thermocouple correction: added to the received temperature (see temperature_corrected) --- */
static int32_t correction_matrix, correction_punch;
static int32_t next_start_correction_matrix, next_start_correction_punch;

static const uint8_t correction_label_matrix[] = {М,а,т,р,и,ц,я,',',' ','C',' ',' ',' '};
static const uint8_t correction_label_matrix_english[] = {'M','a','t','r','i','x',',',' ','C',' ',' ',' ',' '};
static const uint8_t correction_label_punch[]  = {П,у,а,н,с,о,н,',',' ','C',' ',' ',' '};
static const uint8_t correction_label_punch_english[] = {'P','u','n','c','h',',',' ','C',' ',' ',' ',' ',' '};

static const struct settings_field_description correction_fields[]={
	{ correction_label_matrix, &correction_matrix, -50, 50, 5, SETTINGS_FORMAT_SIGNED, correction_label_matrix_english },
	{ correction_label_punch,  &correction_punch,  -50, 50, 5, SETTINGS_FORMAT_SIGNED, correction_label_punch_english },
};

static void correction_leave(void){

	if(Stanok.correct_temp_matrix != correction_matrix) next_start_correction_matrix = correction_matrix;
	if(Stanok.correct_temp_punch  != correction_punch)  next_start_correction_punch  = correction_punch;
	Stanok.correct_temp_matrix = (int16_t)correction_matrix;
	Stanok.correct_temp_punch  = (int16_t)correction_punch;
}

static const struct settings_screen_description correction_settings={
	.screen = &Screen_correction, .fields = correction_fields,
	.field_count = sizeof(correction_fields)/sizeof(correction_fields[0]), .first_row = 2, .leave = correction_leave,
};

/* --- 3. CAN of the panel: node-ID, bit rate, where the temperatures and the inputs are in the frames ---
 * A temperature is ID + start bit + length, an input is ID + bit number (0..63 over the 8 data bytes);
 * the 64-bit masks and bit offsets of Stanok are made from them. Changes are applied at once (filters, bit rate). */
struct can_panel_settings{
	int32_t node_id, bitrate;
	int32_t matrix_id, matrix_bit, matrix_length;
	int32_t punch_id, punch_bit, punch_length;
	int32_t counter_id, counter_bit;
	int32_t cylinder_id, cylinder_bit;
	int32_t button_id, button_bit;
	int32_t mains_id, mains_bit;
};
static struct can_panel_settings can_settings;
static struct can_panel_settings next_start_can_settings;

static const uint8_t can_label_node[]           = {'N','o','d','e','-','I','D',' ',' ',' ',' ',' ',' '};
static const uint8_t can_label_node_english[] = {'N','o','d','e','-','I','D',' ',' ',' ',' ',' ',' '};
static const uint8_t can_label_bitrate[]        = {Ш,в,и,д,к,'i',с,т,ь,' ',' ',' ',' '};
static const uint8_t can_label_bitrate_english[] = {'B','i','t',' ','r','a','t','e',' ',' ',' ',' ',' '};
static const uint8_t can_label_matrix_id[]      = {'T',' ',м,а,т,р,'.',' ','I','D',' ',' ',' '};
static const uint8_t can_label_matrix_id_english[] = {'T',' ','m','a','t','r','.',' ','I','D',' ',' ',' '};
static const uint8_t can_label_matrix_bit[]     = {'T',' ',м,а,т,р,'.',' ',б,'i',т,' ',' '};
static const uint8_t can_label_matrix_bit_english[] = {'T',' ','m','a','t','r','.',' ','b','i','t',' ',' '};
static const uint8_t can_label_matrix_length[]  = {'T',' ',м,а,т,р,'.',' ',д,о,в,ж,'.'};
static const uint8_t can_label_matrix_length_english[] = {'T',' ','m','a','t','r','.',' ','l','e','n','.',' '};
static const uint8_t can_label_punch_id[]       = {'T',' ',п,у,а,н,'.',' ','I','D',' ',' ',' '};
static const uint8_t can_label_punch_id_english[] = {'T',' ','p','u','n','c','h',' ','I','D',' ',' ',' '};
static const uint8_t can_label_punch_bit[]      = {'T',' ',п,у,а,н,'.',' ',б,'i',т,' ',' '};
static const uint8_t can_label_punch_bit_english[] = {'T',' ','p','u','n','c','h',' ','b','i','t',' ',' '};
static const uint8_t can_label_punch_length[]   = {'T',' ',п,у,а,н,'.',' ',д,о,в,ж,'.'};
static const uint8_t can_label_punch_length_english[] = {'T',' ','p','u','n','c','h',' ','l','e','n','.',' '};
static const uint8_t can_label_counter_id[]     = {Л,'i',ч,'i',л,ь,н,'.',' ','I','D',' ',' '};
static const uint8_t can_label_counter_id_english[] = {'C','o','u','n','t','e','r',' ','I','D',' ',' ',' '};
static const uint8_t can_label_counter_bit[]    = {Л,'i',ч,'i',л,ь,н,'.',' ',б,'i',т,' '};
static const uint8_t can_label_counter_bit_english[] = {'C','o','u','n','t','e','r',' ','b','i','t',' ',' '};
static const uint8_t can_label_cylinder_id[]    = {П,н,е,в,м,о,' ','I','D',' ',' ',' ',' '};
static const uint8_t can_label_cylinder_id_english[] = {'P','n','e','u','m','o',' ','I','D',' ',' ',' ',' '};
static const uint8_t can_label_cylinder_bit[]   = {П,н,е,в,м,о,' ',б,'i',т,' ',' ',' '};
static const uint8_t can_label_cylinder_bit_english[] = {'P','n','e','u','m','o',' ','b','i','t',' ',' ',' '};
static const uint8_t can_label_button_id[]      = {К,н,о,п,к,а,' ','I','D',' ',' ',' ',' '};
static const uint8_t can_label_button_id_english[] = {'B','u','t','t','o','n',' ','I','D',' ',' ',' ',' '};
static const uint8_t can_label_button_bit[]     = {К,н,о,п,к,а,' ',б,'i',т,' ',' ',' '};
static const uint8_t can_label_button_bit_english[] = {'B','u','t','t','o','n',' ','b','i','t',' ',' ',' '};
static const uint8_t can_label_mains_id[]       = {'2','3','0',В,' ','I','D',' ',' ',' ',' ',' ',' '};
static const uint8_t can_label_mains_id_english[] = {'2','3','0','V',' ','I','D',' ',' ',' ',' ',' ',' '};
static const uint8_t can_label_mains_bit[]      = {'2','3','0',В,' ',б,'i',т,' ',' ',' ',' ',' '};
static const uint8_t can_label_mains_bit_english[] = {'2','3','0','V',' ','b','i','t',' ',' ',' ',' ',' '};

static const struct settings_field_description can_fields[]={
	{ can_label_node,          &can_settings.node_id,       1, 127,   10,  SETTINGS_FORMAT_DECIMAL, can_label_node_english },
	{ can_label_bitrate,       &can_settings.bitrate,       0, 1,     1,   SETTINGS_FORMAT_BITRATE, can_label_bitrate_english },
	{ can_label_matrix_id,     &can_settings.matrix_id,     1, 0x7FF, 0x10, SETTINGS_FORMAT_HEX, can_label_matrix_id_english    },
	{ can_label_matrix_bit,    &can_settings.matrix_bit,    0, 63,    8,   SETTINGS_FORMAT_DECIMAL, can_label_matrix_bit_english },
	{ can_label_matrix_length, &can_settings.matrix_length, 1, 32,    4,   SETTINGS_FORMAT_DECIMAL, can_label_matrix_length_english },
	{ can_label_punch_id,      &can_settings.punch_id,      1, 0x7FF, 0x10, SETTINGS_FORMAT_HEX, can_label_punch_id_english    },
	{ can_label_punch_bit,     &can_settings.punch_bit,     0, 63,    8,   SETTINGS_FORMAT_DECIMAL, can_label_punch_bit_english },
	{ can_label_punch_length,  &can_settings.punch_length,  1, 32,    4,   SETTINGS_FORMAT_DECIMAL, can_label_punch_length_english },
	{ can_label_counter_id,    &can_settings.counter_id,    1, 0x7FF, 0x10, SETTINGS_FORMAT_HEX, can_label_counter_id_english    },
	{ can_label_counter_bit,   &can_settings.counter_bit,   0, 63,    8,   SETTINGS_FORMAT_DECIMAL, can_label_counter_bit_english },
	{ can_label_cylinder_id,   &can_settings.cylinder_id,   1, 0x7FF, 0x10, SETTINGS_FORMAT_HEX, can_label_cylinder_id_english    },
	{ can_label_cylinder_bit,  &can_settings.cylinder_bit,  0, 63,    8,   SETTINGS_FORMAT_DECIMAL, can_label_cylinder_bit_english },
	{ can_label_button_id,     &can_settings.button_id,     1, 0x7FF, 0x10, SETTINGS_FORMAT_HEX, can_label_button_id_english    },
	{ can_label_button_bit,    &can_settings.button_bit,    0, 63,    8,   SETTINGS_FORMAT_DECIMAL, can_label_button_bit_english },
	{ can_label_mains_id,      &can_settings.mains_id,      1, 0x7FF, 0x10, SETTINGS_FORMAT_HEX, can_label_mains_id_english    },
	{ can_label_mains_bit,     &can_settings.mains_bit,     0, 63,    8,   SETTINGS_FORMAT_DECIMAL, can_label_mains_bit_english },
};

static uint64_t mask_read(const uint32_t* mask){ return ((uint64_t)mask[1] << 32) | mask[0]; }
static void mask_write(uint32_t* mask, uint64_t value){ mask[0] = (uint32_t)value; mask[1] = (uint32_t)(value >> 32); }

static int32_t mask_first_bit(uint64_t mask){        // number of the lowest set bit, 0 for an empty mask
	int32_t bit = 0;
	if(!mask) return 0;
	while(!(mask & 1)){ mask >>= 1; bit++; }
	return bit;
}

static int32_t mask_length(uint64_t mask){           // number of set bits
	int32_t length = 0;
	while(mask){ length += mask & 1; mask >>= 1; }
	return length;
}

static uint64_t mask_field(int32_t first_bit, int32_t length){
	if(first_bit + length > 64) length = 64 - first_bit;   // the field must end inside the 8 data bytes
	return (((uint64_t)1 << length) - 1) << first_bit;     // length is 1..32 here
}

/* Settings block <-> the editable values (menu screen, and the SDO copy of the values used after a reset) */
static void can_settings_from_stanok(struct can_panel_settings* settings, const struct Ram_to_Flash_block* source){

	settings->node_id       = source->node_id;
	settings->bitrate       = source->can_speed ? 1 : 0;
	settings->matrix_id     = source->id_matrix;
	settings->matrix_bit    = mask_first_bit(mask_read(source->matrix_mask));
	settings->matrix_length = mask_length(mask_read(source->matrix_mask));
	settings->punch_id      = source->id_punch;
	settings->punch_bit     = mask_first_bit(mask_read(source->punch_mask));
	settings->punch_length  = mask_length(mask_read(source->punch_mask));
	settings->counter_id    = source->id_counter;
	settings->counter_bit   = mask_first_bit(mask_read(source->counter_mask));
	settings->cylinder_id   = source->id_cylindr;
	settings->cylinder_bit  = mask_first_bit(mask_read(source->cylindr_mask));
	settings->button_id     = source->id_button;
	settings->button_bit    = mask_first_bit(mask_read(source->button_mask));
	settings->mains_id      = source->id_mains;
	settings->mains_bit     = mask_first_bit(mask_read(source->mains_mask));
}

static void can_settings_to_stanok(const struct can_panel_settings* settings, struct Ram_to_Flash_block* target){

	target->node_id   = (uint8_t)settings->node_id;
	target->can_speed = (uint8_t)settings->bitrate;
	target->id_matrix = settings->matrix_id;
	mask_write(target->matrix_mask, mask_field(settings->matrix_bit, settings->matrix_length));
	target->bit_offset[0] = (uint8_t)settings->matrix_bit;
	target->id_punch  = settings->punch_id;
	mask_write(target->punch_mask, mask_field(settings->punch_bit, settings->punch_length));
	target->bit_offset[1] = (uint8_t)settings->punch_bit;
	target->id_counter = settings->counter_id;
	mask_write(target->counter_mask, mask_field(settings->counter_bit, 1));
	target->id_cylindr = settings->cylinder_id;
	mask_write(target->cylindr_mask, mask_field(settings->cylinder_bit, 1));
	target->id_button  = settings->button_id;
	mask_write(target->button_mask, mask_field(settings->button_bit, 1));
	target->id_mains   = settings->mains_id;
	mask_write(target->mains_mask, mask_field(settings->mains_bit, 1));
}

static void can_settings_load(void){ can_settings_from_stanok(&can_settings, &Stanok); }

void panel_can_reconfigure(void);      // src/main.c: bit rate and receive filters from Stanok, CAN restarted
void panel_apply_node_id(void);        // below: CANopen identifiers from Stanok.node_id

static void can_settings_leave(void){

	struct Ram_to_Flash_block before = Stanok;

	can_settings_to_stanok(&can_settings, &Stanok);

	if(memcmp(&before, &Stanok, sizeof(Stanok)) != 0){
		panel_apply_node_id();                     // CANopen identifiers from the new node-ID
		panel_can_reconfigure();                   // bit rate and receive filters
		temperature_timeout_restart();             // a new temperature source gets a full timeout
		next_start_can_settings = can_settings;    // changed in the menu: the menu values replace those written over SDO
	}
}

static const struct settings_screen_description can_panel_settings_description={
	.screen = &Screen_can_settings, .fields = can_fields,
	.field_count = sizeof(can_fields)/sizeof(can_fields[0]), .first_row = 1, .leave = can_settings_leave,
};

/* --- 4. CAN outputs: the command frames for the heaters and the cylinder relay ---
 * Each output is a frame ID + the output bit (0..7) of the command "value byte 0, mask byte 1":
 * on = (1 << bit) | (1 << bit) << 8, off = (1 << bit) << 8. Before a mapping changes, the old output is
 * switched off once, so nothing stays on at the PLC; outputs_state_refresh() then sends the state to the new one. */
struct can_outputs_settings{
	int32_t matrix_heater_id, matrix_heater_bit;
	int32_t punch_heater_id,  punch_heater_bit;
	int32_t cylinder_id,      cylinder_bit;
};
static struct can_outputs_settings can_outputs;
static struct can_outputs_settings next_start_can_outputs;

static const uint8_t outputs_label_matrix_id[]  = {Н,а,г,р,'.',м,а,т,р,'.',' ','I','D'};
static const uint8_t outputs_label_matrix_id_english[] = {'H','e','a','t','.','m','a','t','r','.',' ','I','D'};
static const uint8_t outputs_label_matrix_bit[] = {Н,а,г,р,'.',м,а,т,р,'.',б,'i',т};
static const uint8_t outputs_label_matrix_bit_english[] = {'H','e','a','t','.','m','a','t','r','.','b','i','t'};
static const uint8_t outputs_label_punch_id[]   = {Н,а,г,р,'.',п,у,а,н,'.',' ','I','D'};
static const uint8_t outputs_label_punch_id_english[] = {'H','e','a','t','.','p','u','n','.',' ','I','D',' '};
static const uint8_t outputs_label_punch_bit[]  = {Н,а,г,р,'.',п,у,а,н,'.',б,'i',т};
static const uint8_t outputs_label_punch_bit_english[] = {'H','e','a','t','.','p','u','n','.',' ','b','i','t'};
static const uint8_t outputs_label_cylinder_id[]  = {Ц,и,л,'i',н,д,р,' ','I','D',' ',' ',' '};
static const uint8_t outputs_label_cylinder_id_english[] = {'C','y','l','i','n','d','e','r',' ','I','D',' ',' '};
static const uint8_t outputs_label_cylinder_bit[] = {Ц,и,л,'i',н,д,р,' ',б,'i',т,' ',' '};
static const uint8_t outputs_label_cylinder_bit_english[] = {'C','y','l','i','n','d','e','r',' ','b','i','t',' '};

static const struct settings_field_description can_outputs_fields[]={
	{ outputs_label_matrix_id,     &can_outputs.matrix_heater_id,  1, 0x7FF, 0x10, SETTINGS_FORMAT_HEX, outputs_label_matrix_id_english     },
	{ outputs_label_matrix_bit,    &can_outputs.matrix_heater_bit, 0, 7,     1,    SETTINGS_FORMAT_DECIMAL, outputs_label_matrix_bit_english },
	{ outputs_label_punch_id,      &can_outputs.punch_heater_id,   1, 0x7FF, 0x10, SETTINGS_FORMAT_HEX, outputs_label_punch_id_english     },
	{ outputs_label_punch_bit,     &can_outputs.punch_heater_bit,  0, 7,     1,    SETTINGS_FORMAT_DECIMAL, outputs_label_punch_bit_english },
	{ outputs_label_cylinder_id,   &can_outputs.cylinder_id,       1, 0x7FF, 0x10, SETTINGS_FORMAT_HEX, outputs_label_cylinder_id_english     },
	{ outputs_label_cylinder_bit,  &can_outputs.cylinder_bit,      0, 7,     1,    SETTINGS_FORMAT_DECIMAL, outputs_label_cylinder_bit_english },
};

static uint32_t output_frame_identifier(const CAN_TxMailBox_TypeDef* frame){ return frame->TIR >> 21; }

static uint32_t output_frame_bit(const CAN_TxMailBox_TypeDef* frame){      // the bit of the mask byte
	uint32_t mask = (frame->TDLR >> 8) & 0xFF;
	uint32_t bit = 0;
	while(mask > 1){ mask >>= 1; bit++; }
	return bit;
}

/* Build the "on" and "off" command frames of one output */
static void output_frames_build(CAN_TxMailBox_TypeDef* on, CAN_TxMailBox_TypeDef* off, uint32_t identifier, uint32_t bit){

	on->TIR   = off->TIR  = (identifier << 21) | 0x01;
	on->TDTR  = off->TDTR = 2;
	on->TDHR  = off->TDHR = 0;
	on->TDLR  = (1u << bit) | ((1u << bit) << 8);
	off->TDLR = (1u << bit) << 8;
}

static void can_outputs_from_stanok(struct can_outputs_settings* outputs, const struct Ram_to_Flash_block* source){

	outputs->matrix_heater_id  = output_frame_identifier(&source->msg_matrix_on);
	outputs->matrix_heater_bit = output_frame_bit(&source->msg_matrix_on);
	outputs->punch_heater_id   = output_frame_identifier(&source->msg_punch_on);
	outputs->punch_heater_bit  = output_frame_bit(&source->msg_punch_on);
	outputs->cylinder_id       = output_frame_identifier(&source->msg_delay_on);
	outputs->cylinder_bit      = output_frame_bit(&source->msg_delay_on);
}

/* Frames only (nothing is sent): for the record saved to flash */
static void can_outputs_to_stanok(const struct can_outputs_settings* outputs, struct Ram_to_Flash_block* target){

	output_frames_build(&target->msg_matrix_on, &target->msg_matrix_off, outputs->matrix_heater_id, outputs->matrix_heater_bit);
	output_frames_build(&target->msg_punch_on,  &target->msg_punch_off,  outputs->punch_heater_id,  outputs->punch_heater_bit);
	output_frames_build(&target->msg_delay_on,  &target->msg_delay_off,  outputs->cylinder_id,      outputs->cylinder_bit);
}

static void can_outputs_load(void){ can_outputs_from_stanok(&can_outputs, &Stanok); }

/* One output: if its mapping changed, switch the old output off and build the new frames */
static void can_output_apply(CAN_TxMailBox_TypeDef* on, CAN_TxMailBox_TypeDef* off, int32_t identifier, int32_t bit){

	if(output_frame_identifier(on) == (uint32_t)identifier && output_frame_bit(on) == (uint32_t)bit) return;
	CAN_transmit(off);                            // the old output must not stay on
	output_frames_build(on, off, identifier, bit);
	printk("CAN     output 0x%03X bit %u\n", identifier, bit);
}

static void can_outputs_leave(void){

	struct can_outputs_settings before;

	can_outputs_from_stanok(&before, &Stanok);
	if(memcmp(&before, &can_outputs, sizeof(before)) == 0) return;   // nothing changed: values written over SDO are kept

	can_output_apply(&Stanok.msg_matrix_on, &Stanok.msg_matrix_off, can_outputs.matrix_heater_id, can_outputs.matrix_heater_bit);
	can_output_apply(&Stanok.msg_punch_on,  &Stanok.msg_punch_off,  can_outputs.punch_heater_id,  can_outputs.punch_heater_bit);
	can_output_apply(&Stanok.msg_delay_on,  &Stanok.msg_delay_off,  can_outputs.cylinder_id,      can_outputs.cylinder_bit);
	next_start_can_outputs = can_outputs;
}

/* --- 5. SDO while the machine works (Operational): 0 off, 1 read only, 2 read and write.
 * In the setup mode (NMT pre-operational) SDO always answers in full, in Stopped never. */
static int32_t sdo_operational_access_setting;

static const uint8_t sdo_label_operational[] = {У,' ',р,о,б,о,т,'i',' ',' ',' ',' ',' '};
static const uint8_t sdo_label_operational_english[] = {'A','t',' ','w','o','r','k',' ',' ',' ',' ',' ',' '};

static const struct settings_field_description sdo_fields[]={
	{ sdo_label_operational, &sdo_operational_access_setting, 0, 2, 1, SETTINGS_FORMAT_SDO_ACCESS, sdo_label_operational_english },
};

static void sdo_settings_leave(void){ Stanok.sdo_operational_access = (uint8_t)sdo_operational_access_setting; }

static const struct settings_screen_description sdo_settings_description={
	.screen = &Screen_sdo, .fields = sdo_fields,
	.field_count = sizeof(sdo_fields)/sizeof(sdo_fields[0]), .first_row = 2, .leave = sdo_settings_leave,
};

static const struct settings_screen_description can_outputs_description={
	.screen = &Screen_can_outputs, .fields = can_outputs_fields,
	.field_count = sizeof(can_outputs_fields)/sizeof(can_outputs_fields[0]), .first_row = 2, .leave = can_outputs_leave,
};

/* ---- Settings in flash (NVS, storage_partition 2 x 2 KB) ----
 * Written only by "Зберегти та вийти" and the SDO "save" command (0x1010); read once at start-up.
 * Records: 1 - Stanok (thermostats, relay, corrections, CAN inputs/outputs, node-ID, bit rate),
 *          2 - the 7 slots, 3 - the active program. A record of another version or size is ignored (defaults stay).
 * What is written: Stanok with the next_start_* values, see "Settings for the next start".
 * Not stored: the product counter, the runtime state words (heater on, faults). */
#define SETTINGS_STORAGE_VERSION   1
#define NVS_ID_STANOK              1
#define NVS_ID_SLOTS               2
#define NVS_ID_ACTIVE_PROGRAM      3

struct settings_record{
	uint16_t version;
	uint16_t size;
	struct Ram_to_Flash_block stanok;
};

static struct nvs_fs* settings_storage;
static struct settings_record settings_record_buffer;          // static: too big for a thread stack

void panel_settings_storage_set(struct nvs_fs* storage){ settings_storage = storage; }

/* The runtime words of Stanok always start from the defaults, whatever is in flash */
static void settings_runtime_fields_reset(struct Ram_to_Flash_block* settings){

	settings->stat_matrix = defStanok.stat_matrix;
	settings->stat_punch  = defStanok.stat_punch;
	settings->stat_delay  = defStanok.stat_delay;
	memcpy(settings->status_object, defStanok.status_object, sizeof(settings->status_object));
}

static void settings_load(void){

	uint8_t program;

	memcpy(slot_settings, slot_panel_default, sizeof(slot_settings));
	if(!settings_storage) return;

	if(nvs_read(settings_storage, NVS_ID_STANOK, &settings_record_buffer, sizeof(settings_record_buffer)) == sizeof(settings_record_buffer)
	   && settings_record_buffer.version == SETTINGS_STORAGE_VERSION && settings_record_buffer.size == sizeof(Stanok)){
		Stanok = settings_record_buffer.stanok;
		settings_runtime_fields_reset(&Stanok);
	}else{
		printk("NVS     no saved settings, defaults\n");
		return;
	}
	if(nvs_read(settings_storage, NVS_ID_SLOTS, slot_settings, sizeof(slot_settings)) != sizeof(slot_settings)){
		memcpy(slot_settings, slot_panel_default, sizeof(slot_settings));
	}
	if(nvs_read(settings_storage, NVS_ID_ACTIVE_PROGRAM, &program, 1) == 1 && program <= MENU_MANUAL){
		active_program = program;
	}
}

/* After start-up: the settings for the next start are the working ones */
static void next_start_settings_load(void){

	memcpy(next_start_slots, slot_settings, sizeof(next_start_slots));
	next_start_program = active_program ? active_program - MENU_D200 : PROGRAM_NONE;
	next_start_correction_matrix = Stanok.correct_temp_matrix;
	next_start_correction_punch  = Stanok.correct_temp_punch;
	next_start_language          = interface_language;
	next_start_heartbeat_period  = Stanok.heartbeat_period_ms;
	can_settings_from_stanok(&next_start_can_settings, &Stanok);
	can_outputs_from_stanok(&next_start_can_outputs, &Stanok);
}

/* "Зберегти та вийти" and SDO 0x1010: write what changed (NVS skips identical records); the write counter grows only
 * on a real change. Returns 0 or a negative error. */
static int settings_save(void){

	int result;
	uint8_t program = (next_start_program == PROGRAM_NONE) ? 0 : (uint8_t)(MENU_D200 + next_start_program);

	if(!settings_storage){ printk("NVS     not available\n"); return -ENODEV; }

	if(nvs_read(settings_storage, NVS_ID_STANOK, &settings_record_buffer, sizeof(settings_record_buffer)) != sizeof(settings_record_buffer)
	   || settings_record_buffer.version != SETTINGS_STORAGE_VERSION || settings_record_buffer.size != sizeof(Stanok)){
		memset(&settings_record_buffer, 0, sizeof(settings_record_buffer));     // nothing usable saved yet
	}
	uint32_t writes = settings_record_buffer.stanok.counter_wr_flash;

	settings_record_buffer.version = SETTINGS_STORAGE_VERSION;
	settings_record_buffer.size    = sizeof(Stanok);
	settings_record_buffer.stanok  = Stanok;
	settings_runtime_fields_reset(&settings_record_buffer.stanok);
	settings_record_buffer.stanok.correct_temp_matrix = (int16_t)next_start_correction_matrix;
	settings_record_buffer.stanok.correct_temp_punch  = (int16_t)next_start_correction_punch;
	settings_record_buffer.stanok.language            = (uint8_t)next_start_language;
	settings_record_buffer.stanok.heartbeat_period_ms = (uint16_t)next_start_heartbeat_period;
	can_settings_to_stanok(&next_start_can_settings, &settings_record_buffer.stanok);
	can_outputs_to_stanok(&next_start_can_outputs, &settings_record_buffer.stanok);
	settings_record_buffer.stanok.counter_wr_flash = writes;      // compare without the counter
	result = nvs_write(settings_storage, NVS_ID_STANOK, &settings_record_buffer, sizeof(settings_record_buffer));
	if(result > 0){                                               // really written: count it
		settings_record_buffer.stanok.counter_wr_flash = ++writes;
		Stanok.counter_wr_flash = writes;
		result = nvs_write(settings_storage, NVS_ID_STANOK, &settings_record_buffer, sizeof(settings_record_buffer));
	}
	if(result >= 0) result = nvs_write(settings_storage, NVS_ID_SLOTS, next_start_slots, sizeof(next_start_slots));
	if(result >= 0) result = nvs_write(settings_storage, NVS_ID_ACTIVE_PROGRAM, &program, 1);

	if(result < 0){ printk("NVS     save failed (%d)\n", result); return result; }
	printk("NVS     saved (writes %u)\n", writes);
	if(next_start_changed_by_sdo) printk("NVS     SDO settings: after reset\n");
	next_start_changed_by_sdo = 0;                                // saved: the next save says it only after new writes
	return 0;
}

/* SDO 0x1011 "load": the saved records are deleted, the defaults are used after the next reset */
static int settings_restore_defaults(void){

	int result = 0;

	if(!settings_storage) return -ENODEV;
	for(uint16_t identifier = NVS_ID_STANOK; identifier <= NVS_ID_ACTIVE_PROGRAM && result >= 0; identifier++){
		result = nvs_delete(settings_storage, identifier);
		if(result == -ENOENT) result = 0;
	}
	if(result < 0) printk("NVS     restore failed (%d)\n", result);
	else           printk("NVS     defaults after reset\n");
	return result;
}

/* ---- CANopen SDO server: object dictionary of the panel ----
 * Expedited SDO only (canopen_sdo.c), requests 0x600 + node, replies 0x580 + node; in full in the setup mode
 * (Pre-operational), at work (Operational) as chosen in the menu "SDO", never in Stopped. The panel is a control module (HMI): measured values (temperatures,
 * inputs) belong to the PLC module, here are only the settings of the panel.
 *   0x1000 device type (0, no profile)           0x1001 error register (bit 0 - thermocouple fault)
 *   0x1008 device name "HMI1"                    0x100A software version
 *   0x1010:1 write "save" (0x65766173) -> flash  0x1011:1 write "load" (0x64616F6C) -> defaults after reset
 *   0x1017 heartbeat period, ms (0 - off)        0x1018 identity: vendor, product, revision, serial (from the UID)
 *   0x2000..0x2006 programs (slots 0..6, 6 = "Налаштований"): 1 matrix on, 2 matrix off, 3 punch on, 4 punch off,
 *                  5 relay delay x100 ms
 *   0x2010 active program (slot 0..6, 0xFF - none)
 *   0x2020:1,2 thermocouple correction of the matrix / punch, °C
 *   0x2030:1 node-ID, :2 bit rate (0 - 500, 1 - 1000 kbit/s)
 *   0x2031/0x2032 temperature of the matrix / punch: 1 frame ID, 2 start bit, 3 length
 *   0x2033 counter, 0x2034 cylinder, 0x2035 button, 0x2036 mains 230 V: 1 frame ID, 2 bit
 *   0x2037/0x2038/0x2039 outputs matrix heater / punch heater / cylinder relay: 1 frame ID, 2 output bit 0..7
 *   0x2040 product counter (write 0 - reset, at once: a command, not a setting)
 *   0x2041 interface language (0 - Ukrainian, 1 - English)
 * A written value goes only to the copy for the next start (next_start_*, also read back from it): it works after
 * "save" (0x1010) and a reset of the node (NMT 000: 81 node, or power). */
#include "canopen_sdo.h"

#define PANEL_DEVICE_NAME       0x31494D48u      // "HMI1" (visible string, first byte 'H')
#define PANEL_SOFTWARE_VERSION  0x00302E31u      // "1.0"
#define PANEL_PRODUCT_CODE      0x0000F072u
#define PANEL_REVISION_NUMBER   0x00010000u      // 1.0
#define SDO_SIGNATURE_SAVE      0x65766173u      // "save"
#define SDO_SIGNATURE_LOAD      0x64616F6Cu      // "load"

enum panel_sdo_command{ PANEL_SDO_COMMAND_NONE, PANEL_SDO_COMMAND_SAVE, PANEL_SDO_COMMAND_LOAD };
static volatile uint8_t panel_sdo_command;       // set in the process thread, carried out in the interface thread

/* -- handlers -- */
static uint32_t sdo_read_error_register(const struct sdo_object* object, uint32_t* value){
	*value = (*(msg_matrix.data_msg) == TEMP_FAULT || *(msg_punch.data_msg) == TEMP_FAULT) ? 0x01 : 0x00;
	return SDO_ABORT_NONE;
}

static uint32_t sdo_read_one(const struct sdo_object* object, uint32_t* value){   // 0x1010:1, 0x1011:1
	*value = 1;                                   // saves / restores on command
	return SDO_ABORT_NONE;
}

static uint32_t sdo_write_save(const struct sdo_object* object, int32_t value){
	if((uint32_t)value != SDO_SIGNATURE_SAVE) return SDO_ABORT_STORE_FAILED;
	panel_sdo_command = PANEL_SDO_COMMAND_SAVE;   // flash writing in the interface thread, the reply follows from there
	return SDO_REPLY_DEFERRED;
}

static uint32_t sdo_write_load(const struct sdo_object* object, int32_t value){
	if((uint32_t)value != SDO_SIGNATURE_LOAD) return SDO_ABORT_STORE_FAILED;
	panel_sdo_command = PANEL_SDO_COMMAND_LOAD;
	return SDO_REPLY_DEFERRED;
}

static uint32_t sdo_read_serial_number(const struct sdo_object* object, uint32_t* value){
	const volatile uint32_t* unique_identifier = (const volatile uint32_t*)UID_BASE;
	*value = unique_identifier[0] ^ unique_identifier[1] ^ unique_identifier[2];
	return SDO_ABORT_NONE;
}

static uint32_t sdo_read_product_counter(const struct sdo_object* object, uint32_t* value){
	*value = *(msg_counter.data_msg);
	return SDO_ABORT_NONE;
}

static uint32_t sdo_write_product_counter(const struct sdo_object* object, int32_t value){
	if(value != 0) return SDO_ABORT_VALUE_INVALID;   // only a reset
	*(msg_counter.data_msg) = 0;
	*(msg_counter.status) = 1;                       // the counter widget is drawn again
	return SDO_ABORT_NONE;
}

/* a setting was written: only the copy for the next start, the running panel keeps its values */
static void sdo_setting_written(const struct sdo_object* object){ next_start_changed_by_sdo = 1; }

/* -- table -- */
#define SDO_CONSTANT(index, subindex, size, value) \
	{ index, subindex, size, SDO_ACCESS_READ_ONLY, NULL, (int32_t)(value), (int32_t)(value), NULL, NULL, NULL }
#define SDO_HANDLER(index, subindex, size, access, minimum, maximum, read, write) \
	{ index, subindex, size, access, NULL, minimum, maximum, read, write, NULL }
#define SDO_SETTING(index, subindex, size, variable, minimum, maximum) \
	{ index, subindex, size, SDO_ACCESS_READ_WRITE, &(variable), minimum, maximum, NULL, NULL, sdo_setting_written }
#define SDO_SLOT(slot) \
	SDO_CONSTANT(0x2000 + (slot), 0, 1, 5), \
	SDO_SETTING(0x2000 + (slot), 1, 2, next_start_slots[slot].matrix_on_temperature,  0, TEMP_MAX), \
	SDO_SETTING(0x2000 + (slot), 2, 2, next_start_slots[slot].matrix_off_temperature, 0, TEMP_MAX), \
	SDO_SETTING(0x2000 + (slot), 3, 2, next_start_slots[slot].punch_on_temperature,   0, TEMP_MAX), \
	SDO_SETTING(0x2000 + (slot), 4, 2, next_start_slots[slot].punch_off_temperature,  0, TEMP_MAX), \
	SDO_SETTING(0x2000 + (slot), 5, 2, next_start_slots[slot].relay_delay,            1, 600)

static const struct sdo_object panel_object_dictionary[]={
	SDO_CONSTANT(0x1000, 0, 4, 0),
	SDO_HANDLER (0x1001, 0, 1, SDO_ACCESS_READ_ONLY,  0, 0, sdo_read_error_register, NULL),
	SDO_CONSTANT(0x1008, 0, 4, PANEL_DEVICE_NAME),
	SDO_CONSTANT(0x100A, 0, 3, PANEL_SOFTWARE_VERSION),
	SDO_CONSTANT(0x1010, 0, 1, 1),
	SDO_HANDLER (0x1010, 1, 4, SDO_ACCESS_READ_WRITE, 0, 0, sdo_read_one, sdo_write_save),
	SDO_CONSTANT(0x1011, 0, 1, 1),
	SDO_HANDLER (0x1011, 1, 4, SDO_ACCESS_READ_WRITE, 0, 0, sdo_read_one, sdo_write_load),
	SDO_SETTING (0x1017, 0, 2, next_start_heartbeat_period, 0, 0xFFFF),
	SDO_CONSTANT(0x1018, 0, 1, 4),
	SDO_CONSTANT(0x1018, 1, 4, 0),                               // vendor ID: none registered
	SDO_CONSTANT(0x1018, 2, 4, PANEL_PRODUCT_CODE),
	SDO_CONSTANT(0x1018, 3, 4, PANEL_REVISION_NUMBER),
	SDO_HANDLER (0x1018, 4, 4, SDO_ACCESS_READ_ONLY,  0, 0, sdo_read_serial_number, NULL),

	SDO_SLOT(0), SDO_SLOT(1), SDO_SLOT(2), SDO_SLOT(3), SDO_SLOT(4), SDO_SLOT(5), SDO_SLOT(6),
	SDO_SETTING (0x2010, 0, 1, next_start_program, 0, SLOT_TOTAL - 1),
	SDO_CONSTANT(0x2020, 0, 1, 2),
	SDO_SETTING (0x2020, 1, 2, next_start_correction_matrix, -50, 50),
	SDO_SETTING (0x2020, 2, 2, next_start_correction_punch,  -50, 50),

	SDO_CONSTANT(0x2030, 0, 1, 2),
	SDO_SETTING(0x2030, 1, 1, next_start_can_settings.node_id,       1, 127),
	SDO_SETTING(0x2030, 2, 1, next_start_can_settings.bitrate,       0, 1),
	SDO_CONSTANT(0x2031, 0, 1, 3),
	SDO_SETTING(0x2031, 1, 2, next_start_can_settings.matrix_id,     1, 0x7FF),
	SDO_SETTING(0x2031, 2, 1, next_start_can_settings.matrix_bit,    0, 63),
	SDO_SETTING(0x2031, 3, 1, next_start_can_settings.matrix_length, 1, 32),
	SDO_CONSTANT(0x2032, 0, 1, 3),
	SDO_SETTING(0x2032, 1, 2, next_start_can_settings.punch_id,      1, 0x7FF),
	SDO_SETTING(0x2032, 2, 1, next_start_can_settings.punch_bit,     0, 63),
	SDO_SETTING(0x2032, 3, 1, next_start_can_settings.punch_length,  1, 32),
	SDO_CONSTANT(0x2033, 0, 1, 2),
	SDO_SETTING(0x2033, 1, 2, next_start_can_settings.counter_id,    1, 0x7FF),
	SDO_SETTING(0x2033, 2, 1, next_start_can_settings.counter_bit,   0, 63),
	SDO_CONSTANT(0x2034, 0, 1, 2),
	SDO_SETTING(0x2034, 1, 2, next_start_can_settings.cylinder_id,   1, 0x7FF),
	SDO_SETTING(0x2034, 2, 1, next_start_can_settings.cylinder_bit,  0, 63),
	SDO_CONSTANT(0x2035, 0, 1, 2),
	SDO_SETTING(0x2035, 1, 2, next_start_can_settings.button_id,     1, 0x7FF),
	SDO_SETTING(0x2035, 2, 1, next_start_can_settings.button_bit,    0, 63),
	SDO_CONSTANT(0x2036, 0, 1, 2),
	SDO_SETTING(0x2036, 1, 2, next_start_can_settings.mains_id,      1, 0x7FF),
	SDO_SETTING(0x2036, 2, 1, next_start_can_settings.mains_bit,     0, 63),
	SDO_CONSTANT(0x2037, 0, 1, 2),
	SDO_SETTING(0x2037, 1, 2, next_start_can_outputs.matrix_heater_id,  1, 0x7FF),
	SDO_SETTING(0x2037, 2, 1, next_start_can_outputs.matrix_heater_bit, 0, 7),
	SDO_CONSTANT(0x2038, 0, 1, 2),
	SDO_SETTING(0x2038, 1, 2, next_start_can_outputs.punch_heater_id,   1, 0x7FF),
	SDO_SETTING(0x2038, 2, 1, next_start_can_outputs.punch_heater_bit,  0, 7),
	SDO_CONSTANT(0x2039, 0, 1, 2),
	SDO_SETTING(0x2039, 1, 2, next_start_can_outputs.cylinder_id,       1, 0x7FF),
	SDO_SETTING(0x2039, 2, 1, next_start_can_outputs.cylinder_bit,      0, 7),

	SDO_HANDLER (0x2040, 0, 4, SDO_ACCESS_READ_WRITE, 0, 0, sdo_read_product_counter, sdo_write_product_counter),
	SDO_SETTING (0x2041, 0, 1, next_start_language, LANGUAGE_UKRAINIAN, LANGUAGE_ENGLISH),
};

/* Process thread, a received frame (panel_lock held).
 * Setup mode - NMT "enter pre-operational" (000: 80 node) from the master: SDO answers in full.
 * Machine at work (Operational, as after power-up): as chosen in the menu "SDO" -> "У роботі":
 *   вимк. (default) - no reply at all, чит. - reads only (writes: abort 0x08000022), повн. - in full.
 * Stopped: no reply. Requests without a reply are shown in the terminal too. */
static void panel_sdo_frame(const struct CAN_frame* frame){

	uint8_t access = 2;                                   // pre-operational: read and write

	if(frame->ext) return;
	if(NMT_status == NMT_status_Operational) access = Stanok.sdo_operational_access;
	else if(NMT_status != NMT_status_Pre_Operational) access = 0;

	if(access == 0){
		sdo_server_ignore(frame->id, (const uint8_t*)frame->msg, frame->dlc);
		return;
	}
	sdo_server_process(frame->id, (const uint8_t*)frame->msg, frame->dlc, access == 1);
}

/* Interface thread: "save" / "load" commands (flash) and the terminal log */
static uint8_t panel_sdo_command_running(void){ return panel_sdo_command != PANEL_SDO_COMMAND_NONE; }

static void panel_sdo_service(void){

	uint8_t command = panel_sdo_command;

	if(command != PANEL_SDO_COMMAND_NONE){
		panel_lock();
		int result = (command == PANEL_SDO_COMMAND_SAVE) ? settings_save() : settings_restore_defaults();
		if(command == PANEL_SDO_COMMAND_SAVE && result == 0) settings_unsaved_changes = 0;
		panel_sdo_command = PANEL_SDO_COMMAND_NONE;
		sdo_server_reply_deferred(result == 0 ? SDO_ABORT_NONE : SDO_ABORT_STORE_FAILED);
		panel_unlock();
	}
	sdo_server_log_print();
}

// Test code programm MENU

#define INIT_TEMP 1

void Screen_gkeys(struct TFT_panel* panel){

	uint8_t key = read_keys_buffer(panel->keys_buffer);
	uint8_t stat = 0;
	if(!key)return;//0 - null/ key;
	key &=0b111;

	switch (key){

	case KEY_OK:

		if(Menu_gcursor.current_widget == MENU_SETTINGS_MANUAL){        // settings screens
			manual_mode_before = manual_mode;
			settings_screen_open(panel, &manual_settings);
			break;
		}
		if(Menu_gcursor.current_widget == MENU_SETTINGS_THERMOCOUPLE){
			correction_matrix = Stanok.correct_temp_matrix;
			correction_punch  = Stanok.correct_temp_punch;
			settings_screen_open(panel, &correction_settings);
			break;
		}
		if(Menu_gcursor.current_widget == MENU_LANGUAGE){             // OK switches the language, the menu stays open
			Stanok.language = (Stanok.language == LANGUAGE_ENGLISH) ? LANGUAGE_UKRAINIAN : LANGUAGE_ENGLISH;
			language_apply();
			next_start_language = interface_language;
			settings_unsaved_changes = 1;
			printk("MENU    language %s\n", interface_language == LANGUAGE_ENGLISH ? "EN" : "UA");
			tft_fast_clear(TFT_CAN_module.window);
			tft_build_widgets(&TFT_CAN_module);
			break;
		}
		if(Menu_gcursor.current_widget == MENU_SETTINGS_SDO){
			sdo_operational_access_setting = Stanok.sdo_operational_access;
			settings_screen_open(panel, &sdo_settings_description);
			break;
		}
		if(Menu_gcursor.current_widget == MENU_SETTINGS_CAN_OUTPUTS){
			can_outputs_load();
			settings_screen_open(panel, &can_outputs_description);
			break;
		}
		if(Menu_gcursor.current_widget == MENU_SETTINGS_CAN){
			can_settings_load();
			settings_screen_open(panel, &can_panel_settings_description);
			break;
		}

		if(Menu_gcursor.current_widget <= MENU_MANUAL) active_program = Menu_gcursor.current_widget;

  		panel->screens = panel->screens->next;
  		TFT_CAN_module.window = &Screen1_win;

		  if(Menu_gcursor.current_widget >= MENU_D200 && Menu_gcursor.current_widget <= MENU_MANUAL){
			  uint8_t slot = Menu_gcursor.current_widget - MENU_D200;   // menu item 1..7 -> slot 0..6
			  slot_apply(slot);
			  next_start_program = slot;
			  stat |= INIT_TEMP;
			  printk("MENU    slot %u: %d/%d %d/%d, %d.%d s\n", slot,
					 slot_settings[slot].matrix_on_temperature, slot_settings[slot].matrix_off_temperature,
					 slot_settings[slot].punch_on_temperature,  slot_settings[slot].punch_off_temperature,
					 slot_settings[slot].relay_delay / 10, slot_settings[slot].relay_delay % 10);
		  }
		  if(Menu_gcursor.current_widget == MENU_SAVE_EXIT){ if(settings_save() == 0) settings_unsaved_changes = 0; }
		  if(Menu_gcursor.current_widget == MENU_EXIT && settings_unsaved_changes){
			  printk("MENU    exit: changes not saved\n");
		  }

		  if( stat&INIT_TEMP){
			  thermostat_init(&matrix_thermostat);
		  	  thermostat_init(&punch_thermostat);
		  	  *msg_counter.data_msg = 0;
		  	  tft_convert_data_to_char(counter_data.new_char,counter_data.data,counter_data.len);}

			tft_fast_clear (TFT_CAN_module.window);
			tft_build_widgets(&TFT_CAN_module);

		break;

	case KEY_UP:

		if(Menu_gcursor.current_widget > 1){
			Menu_gcursor.new_widget = Menu_gcursor.current_widget-1l;
			w_gmenu.status = 1;};

		break;

	case KEY_DOWN:

		if( Menu_gcursor.current_widget < (panel->screens->n_widgets -1)){
			Menu_gcursor.new_widget = Menu_gcursor.current_widget+1l;
			w_gmenu.status = 1;};
		break;

	default:
		break;
	};
};

void Screen2_keys(struct TFT_panel* tft){

	uint8_t key = read_keys_buffer(tft->keys_buffer);
	if(!key)return;//0 - null/ key;

	if(key&KEY_OK){

		tft->screens = tft->screens->next;
		TFT_CAN_module.window = &Screen1_win;
		tft_fast_clear (TFT_CAN_module.window);
		tft_build_widgets(&TFT_CAN_module);

	};


};



/*-------------------CAN interrput ----------------*/

struct CAN_frame can_f0;










///////////////// Default LOAD //////////////////////
void default_load_ram(uint8_t* ram, uint8_t* flash,uint32_t size){

	while(size){
		*ram++ = *flash++;
		size--;
	}

};
















///////////////////////////////////////////// OLD //////////////////////////////////////////////////

/*	if(id == idRxPDO1){
				if(NMT_status != NMT_status_Operational) break;

				break;
			}
			if( id == *msg_matrix.id_msg ){
				if(dlc>=2){
				msg_matrix.data_frame[0] =CAN->sFIFOMailBox[0].RDLR;
				msg_matrix.data_frame[1] =CAN->sFIFOMailBox[0].RDHR;
				(*msg_matrix.status) ++;
				};
			}
			if(id == *msg_punch.id_msg){
				if(dlc>=4){
				msg_punch.data_frame[0] =CAN->sFIFOMailBox[0].RDLR;
				msg_punch.data_frame[1] =CAN->sFIFOMailBox[0].RDHR;
				(*msg_punch.status) ++;
				};
			}
			if(id == *msg_counter.id_msg){
				if(dlc>=2){
				msg_counter.data_frame[0] =CAN->sFIFOMailBox[0].RDLR;
				msg_counter.data_frame[1] =CAN->sFIFOMailBox[0].RDHR;
				(*msg_counter.status) ++;
				};
			}
			if(id == *msg_cylindr.id_msg){
				if(dlc>=2){
				msg_cylindr.data_frame[0] =CAN->sFIFOMailBox[0].RDLR;
				msg_cylindr.data_frame[1] =CAN->sFIFOMailBox[0].RDHR;
				(*msg_cylindr.status) ++;
				};
			}
			if(id == *msg_button.id_msg){
				if(dlc>=2){
				msg_button.data_frame[0] =CAN->sFIFOMailBox[0].RDLR;
				msg_button.data_frame[1] =CAN->sFIFOMailBox[0].RDHR;
				(*msg_button.status) ++;
				};
			}

 	  tft_pause_ms = 2000;
	  while(tft_pause_ms){};

	  w_matrix_temp.func(w_matrix_temp.data);
	  w_punch_temp.func(w_punch_temp.data);
	  w_counter_data.func(w_counter_data.data);

	  matrix_data.data++;
	  punch_data.data++;
	  counter_data.data++;

	 if(matrix_data.data == 1000) matrix_data.data = 0;
	 if(punch_data.data == 1000) punch_data.data = 0;
	 if(counter_data.data == 1000000000) counter_data.data = 0;





 *
 *
 	  if(sendTxPDO1){

	  	 	sendTxPDO1 = 0;
	  	 	keys_status = 0;
	  	 	tx_mailbox.TIR = (idTxPDO1 <<21)| 0x01; // addr,std0,data0,TXRQ - send the message
	  	 	tx_mailbox.TDTR = 1;// n to send
	  	 	tx_mailbox.TDLR = keys_status;// d0-d3
	  	 	tx_mailbox.TDHR = 0;// d4-d7

	  	 	if(CAN_transmit(&tx_mailbox))sendTxPDO1 = 1;

	  	  };

	  // test

 *
 *
 *
 *
 *
 *
 *
	  if(rx_msg){

		  rx_msg--;


		  switch(test){

	  	  	  case 0:
	  	  		  tft_command((rx_t1&0xff00)>>8);
	  	  	  break;
	  	  	  case 1:
		  		tft_command((rx_t1&0xff00)>>8);
		  		tft_data8((rx_t1&0x00ff0000)>>16);
		  	  break;
		  	  case 2:
		  		tft_command((rx_t1&0xff00)>>8);
		  		tft_data8((rx_t1&0x00ff0000)>>16);
		  		tft_data8((rx_t1&0xFF000000)>>24);
		  	  break;
		  	  case 3:
			  	tft_command((rx_t1&0xff00)>>8);
			  	tft_data8((rx_t1&0x00ff0000)>>16);
			  	tft_data8((rx_t1&0xFF000000)>>24);
			  	tft_data8(rx_t2&0xFF);
		  	  break;
		  	  case 4:
			  	tft_command((rx_t1&0xff00)>>8);
			  	tft_data8((rx_t1&0x00ff0000)>>16);
			  	tft_data8((rx_t1&0xFF000000)>>24);
			  	tft_data8(rx_t2&0xFF);
			  	tft_data8((rx_t2&0xFF00)>>8);

		  	  break;
		  	  case 5:
			  	tft_command((rx_t1&0xff00)>>8);
			  	tft_data8((rx_t1&0x00ff0000)>>16);
			  	tft_data8((rx_t1&0xFF000000)>>24);
			  	tft_data8(rx_t2&0xFF);
			  	tft_data8((rx_t2&0xFF00)>>8);
			  	tft_data8((rx_t2&0xFF0000)>>16);
		  	  break;
		  	  case 6:
			  	tft_command((rx_t1&0xff00)>>8);
			  	tft_data8((rx_t1&0x00ff0000)>>16);
			  	tft_data8((rx_t1&0xFF000000)>>24);
			  	tft_data8(rx_t2&0xFF);
			  	tft_data8((rx_t2&0xFF00)>>8);
			  	tft_data8((rx_t2&0xFF0000)>>16);
			  	tft_data8((rx_t2&0xFF000000)>>24);
		  	  break;
		  	  case 7:
		  		tft_data8((rx_t1&0xff00)>>8);
			  	tft_data8((rx_t1&0x00ff0000)>>16);
			  	tft_data8((rx_t1&0xFF000000)>>24);
			  	tft_data8(rx_t2&0xFF);
			  	tft_data8((rx_t2&0xFF00)>>8);
			  	tft_data8((rx_t2&0xFF0000)>>16);
			  	tft_data8((rx_t2&0xFF000000)>>24);
		  	  break;
		  	  case 8:
				  tft_command(0x36);
				  tft_data8((rx_t1&0xff00)>>8);
				  Panel_win.color_background = ((rx_t1&0xFF000000)>>24)|(rx_t1&0x00FF0000)>>8;
				  //tft_fast_clear(&Panel_win);
				  //tft_init_widgets(&Panel_win,block_Widgets);
		  	  break;
		  	  case 9:

		  		  if((rx_t1&0xff00)>>8 == 1){

		  			  init_tft_display(init_r61581);

		  		  }else if((rx_t1&0xff00)>>8 == 2){

		  			  init_tft_display(r61581_v2);

		  		  }else{

		  			  init_tft_display(init_ili9486);

		  		  };

		  	  break;




		  	  default:
		  	  break;

		  };



	  };


*/






#ifdef  USE_FULL_ASSERT
/**
  * @brief  Reports the name of the source file and the source line number
  *         where the assert_param error has occurred.
  * @param  file: pointer to the source file name
  * @param  line: assert_param error line source number
  * @retval None
  */

#endif /* USE_FULL_ASSERT */

/* ---------------- Zephyr: early panel initialisation ----------------
 * Called from src/main.c before CAN starts: GPIO ports for the TFT and the default settings
 * (node address and bus speed come from the settings, see panel_apply_node_id). Returns the CAN bit rate in bit/s. */
/* CANopen identifiers from the node address in the settings (Stanok.node_id, set in the menu or over SDO).
 * After changing the address at run time the CAN filters must be added again, so for now it takes effect at restart. */
void panel_apply_node_id(void){

	can_id    = Stanok.node_id & 0x7F;
	can_speed = Stanok.can_speed ? 1 : 0;

	idRxPDO1 = rxPDO1 + can_id;  idRxPDO2 = rxPDO2 + can_id;
	idRxPDO3 = rxPDO3 + can_id;  idRxPDO4 = rxPDO4 + can_id;
	idTxPDO1 = txPDO1 + can_id;  idTxPDO2 = txPDO2 + can_id;
	idTxPDO3 = txPDO3 + can_id;  idTxPDO4 = txPDO4 + can_id;
	idRxSDO = rxSDO + can_id;    idTxSDO = txSDO + can_id;
	heartbroken = 0x700 + can_id;

	// the SDO server answers on the new identifiers at once
	sdo_server_init(panel_object_dictionary, sizeof(panel_object_dictionary)/sizeof(panel_object_dictionary[0]),
			idRxSDO, idTxSDO);
}

uint32_t panel_early_init(void){

	FLASH->ACR |= FLASH_ACR_PRFTBE;    // enable the flash prefetch buffer explicitly (Zephyr enables it by default anyway), as in the CMSIS version

	RCC->AHBENR |= RCC_AHBENR_GPIOAEN | RCC_AHBENR_GPIOBEN;

	GPIOA->MODER |= 0x5555;    GPIOA->OSPEEDR |= 0xFFFF;    // PA0..PA7 - TFT data bus; PA8..PA10 stay inputs (no shift register on the board)
	GPIOB->MODER |= 0x5540;    GPIOB->OSPEEDR |= 0xFFD5;
	GPIOB->BSRR = tft_RD|tft_WR|tft_RS|tft_CS|tft_RST;

	default_load_ram((void*)&Stanok,(void*)&defStanok,sizeof(Stanok));
	settings_load();                   // saved settings over the defaults (NVS mounted by main.c before)
	language_apply();                  // interface texts in the saved language

	panel_apply_node_id();             // CANopen ids from Stanok.node_id
	if(active_program) slot_apply(active_program - MENU_D200);   // thresholds and relay delay of the saved program
	next_start_settings_load();        // SDO and "save" work on this copy

	return can_speed ? 1000000 : 500000;
}

/* IDs for the receive filters (NMT and objects from the settings), without duplicates */
uint32_t panel_rx_ids(uint32_t *ids, uint32_t max){
	const uint32_t cand[] = { 0, Stanok.id_matrix, Stanok.id_punch, Stanok.id_counter,
				  Stanok.id_cylindr, Stanok.id_button,
				  idRxSDO,               // SDO requests 0x600 + node
				};
	uint32_t n = 0;
	for(uint32_t i = 0; i < sizeof(cand)/sizeof(cand[0]); i++){
		uint32_t dup = 0;
		for(uint32_t k = 0; k < n; k++) if(ids[k] == cand[i]) dup = 1;
		if(!dup && n < max) ids[n++] = cand[i];
	}
	return n;
}

void Error_Handler(void){ while(1){} }
