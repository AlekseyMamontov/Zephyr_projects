
/* Panel logic: screens, thermostats, relay delay, product counter, CAN frame viewer.
 * Ported from the bare-metal (CMSIS) firmware of this panel; this file is now the source, edit it directly.
 * Hardware access that is not register level (clocks, bxCAN, timers, watchdog, NVS) lives in src/main.c. */
#include <zephyr/kernel.h>
#include <zephyr/drivers/can.h>
#include <string.h>
#undef IDENTITY   /* Zephyr macro; CANOpen.h redefines it with its own value */
#include "main.h"
#include "tft_detect_controller.h"
#include "terminal.h"

extern struct k_msgq rx_msgq;
extern const struct device *const can_dev;
extern uint32_t can_id;
extern uint8_t NMT_command, NMT_status;

/* Receive a frame from the Zephyr queue. NMT frames (id 0) are handled here (previously in the CEC_CAN handler)
 * and are also returned so that they reach the frame viewer. */
static uint8_t zephyr_read_can(struct CAN_frame *fr, k_timeout_t wait){
	struct can_frame f;
	while(k_msgq_get(&rx_msgq,&f,wait) == 0){
		if((f.flags & CAN_FRAME_RTR) || f.dlc == 0) continue;
		if(f.id == 0){                 /* CiA 301: byte 0 - command, byte 1 - node address (0 = all nodes) */
			if(f.dlc >= 2 && (f.data[1] == 0 || f.data[1] == can_id)){
				NMT_command = f.data[0];
				switch(NMT_command){
				case NMT_start: NMT_status = NMT_status_Operational; break;
				case NMT_pre_operational: NMT_status = NMT_status_Pre_Operational; break;
				case NMT_stop: NMT_status = NMT_status_Stopped; break;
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

static void view_can_machine_off(void){
	view_off_pending = 1 | 2 | 4;
	view_was_on = ((*(matrix_thermostat.stat) & THERMO_ON_OFF) ? 1 : 0) |
	              ((*(punch_thermostat.stat)  & THERMO_ON_OFF) ? 2 : 0);
	*(matrix_thermostat.stat) &= ~THERMO_ON_OFF;
	*(punch_thermostat.stat)  &= ~THERMO_ON_OFF;
	relay_delay = 0;
	*(push_pnevmocylindr.stat) &= ~(RELE_ON | RELE_SEND_ON | RELE_SEND_OFF);
}

// after leaving: switch back on the heaters that were on (inside the on..off hysteresis the thermostat will not switch them on itself)
static void view_can_resume(void){
	if(!view_on_pending) return;
	if((view_on_pending & 1) && !CAN_transmit(matrix_thermostat.msg_on)){ *(matrix_thermostat.stat) |= THERMO_ON_OFF; view_on_pending &= ~1; }
	if((view_on_pending & 2) && !CAN_transmit(punch_thermostat.msg_on)){  *(punch_thermostat.stat)  |= THERMO_ON_OFF; view_on_pending &= ~2; }
}

static void view_can_service(void){
	if(view_off_pending){                 // repeat until all three OFF commands are in the transmit queue
		if((view_off_pending & 1) && !CAN_transmit(matrix_thermostat.msg_off))      view_off_pending &= ~1;
		if((view_off_pending & 2) && !CAN_transmit(punch_thermostat.msg_off))       view_off_pending &= ~2;
		if((view_off_pending & 4) && !CAN_transmit(push_pnevmocylindr.msg_off))     view_off_pending &= ~4;
	}
	panel_lock();
	Screen_view_can_keys(&TFT_CAN_module);
	panel_unlock();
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
#define HEARTBEAT_PERIOD_MS       1000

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

	if((int32_t)(now - heartbeat_next_time) < 0) return;
	heartbeat_next_time = now + HEARTBEAT_PERIOD_MS;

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

	if(TFT_CAN_module.screens == &Screen_view_can) return 1;   // the viewer reads the frames itself

	// message processing (K_NO_WAIT: panel_lock() is held, waiting here would block the interface half)
	if(!zephyr_read_can(&can_msg, K_NO_WAIT)){
		got = 1;

		  can_msg_data = can_msg.msg[1];
		  can_msg_data <<=32;
		  can_msg_data |=can_msg.msg[0];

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


					// _/
				   }else if (!(input_old & KNOPKA) && (input_new & KNOPKA)){
					   // key_down?

					   if(*(msg_button.data_msg) == 1 && (*(push_pnevmocylindr.stat)&RELE_ON) == 0)
						   	   *(push_pnevmocylindr.stat) |= RELE_SEND_ON;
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

	view_can_resume();
	Rele_delay_processing(&push_pnevmocylindr);
	temperature_timeout_check(matrix_temperature_time, &msg_matrix);
	temperature_timeout_check(punch_temperature_time, &msg_punch);
	Thermostat_processing(&matrix_thermostat);
	Thermostat_processing(&punch_thermostat);
	outputs_state_refresh();
	return got ? 0 : 1;        // 1 - the queue was empty, the caller may sleep
}

/* ---- Interface half: keys, drawing, viewer ----
 * Returns 1 when the caller may sleep (normal screens), 0 in the viewer (it waits for frames itself). */
void can_state_report(void);      // src/main.c: CAN state changes -> terminal (printed here, not in the interrupt)

static uint8_t ui_step(void){

	struct   CAN_frame can_msg;

	can_state_report();                               // lowest priority thread: printk never delays the process half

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
		link_shown = 2;                                 // Screen1 is rebuilt on return: draw its link line again
		terminal_screen_service();
		return 1;
	}

	panel_lock();                                     // the key handler changes settings and thermostat state
	TFT_CAN_module.screens->func_keys(&TFT_CAN_module);
	panel_unlock();
	dynamic_build_widgets(&TFT_CAN_module);
	link_indicator_update();
	return 1;
}

/* thread entry of the process half (Zephyr) */
void panel_hw_loop(void){
	for(;;){
		panel_lock();
		uint8_t idle = hw_step();
		panel_unlock();
		panel_alive(PANEL_ALIVE_HW);
		if(idle) panel_idle();                        // viewer: the process is parked
	}
}

int panel_main(void){

	// CAN_FIFOMailBox_TypeDef rx_mailbox;
	CAN_TxMailBox_TypeDef 	tx_mailbox;
	//uint64_t temp;

	default_load_ram((void*)&Stanok,(void*)&defStanok,sizeof(Stanok));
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


/* Keys are sampled every 5 ms into a 16-bit shift register per key (1 = released, the keys are active low).
 * A press is reported when the key is released: 0x00ff = 8 samples pressed, then 8 samples released.
 * UP and DOWN also repeat while held: after 400 ms every 100 ms, after 2 s with KEY_FAST (bigger step in editors);
 * the release that ends a repeat is not reported again. */
#define KEY_FAST                0x08   // added to KEY_UP / KEY_DOWN when the key is held longer than 2 s
#define KEY_REPEAT_DELAY_TICKS  80     // 5 ms ticks: 400 ms before the first repeat
#define KEY_REPEAT_PERIOD_TICKS 20     // then every 100 ms
#define KEY_FAST_TICKS          400    // 2 s

static uint16_t key_hold_ticks[3];
static uint8_t  key_repeated[3];

static uint8_t key_sample(uint8_t pin, uint16_t gpio, uint8_t key_code, uint8_t repeat_allowed){

	tft_keys[pin] <<= 1;
	tft_keys[pin] |= (gpio >> pin) & 1;

	if(tft_keys[pin] == 0x00ff){                         // released after a stable press
		uint8_t repeated = key_repeated[pin];
		key_repeated[pin] = 0;
		key_hold_ticks[pin] = 0;
		return repeated ? 0 : key_code;                  // a repeat already reported this press
	}
	if(!repeat_allowed || tft_keys[pin] != 0x0000){      // not held (stable pressed is 0x0000)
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
};

struct settings_field_description{
	const uint8_t* label;              // 13 characters
	int32_t*       value;
	int32_t        minimum;
	int32_t        maximum;
	uint16_t       fast_step;          // step while the key is held longer than 2 s
	uint8_t        format;             // enum settings_value_format
};

struct settings_screen_description{
	const struct tft_screen*                 screen;     // title widget
	const struct settings_field_description* fields;
	uint8_t                                  field_count;
	uint8_t                                  first_row;
	void (*leave)(void);                                 // apply the edited values
};

#define SETTINGS_HINT_ROW  19
#define SETTINGS_COLUMNS   20

static const struct settings_screen_description* settings_active;
static uint8_t settings_cursor;        // 0..field_count ("Назад" = field_count)
static uint8_t settings_editing;       // 1 - UP/DOWN change the value under the cursor

static const uint8_t settings_text_back[]   = {' ',Н,а,з,а,д};
static const uint8_t settings_hint_select[] = {' ','O','K',' ','-',' ',з,м,'i',н,и,т,и};
static const uint8_t settings_hint_edit[]   = {' ','+','/','-',' ',' ','O','K',' ','-',' ',г,о,т,о,в,о};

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

static uint8_t settings_back_row(void){ return settings_active->first_row + settings_active->field_count + 1; }

static void settings_screen_draw_item(uint8_t item){

	uint8_t  line[SETTINGS_COLUMNS];
	uint16_t background = SETTINGS_SCREEN_BACKGROUND;

	if(item == settings_cursor) background = settings_editing ? color_MAROON : color_BLUE;

	if(item == settings_active->field_count){
		settings_screen_print_row(settings_back_row(), settings_text_back, sizeof(settings_text_back), background);
		return;
	}
	const struct settings_field_description* field = &settings_active->fields[item];
	line[0] = ' ';
	memcpy(line + 1, field->label, 13);
	line[14] = ' ';
	settings_value_text(line + 15, *(field->value), field->format);
	settings_screen_print_row(settings_active->first_row + item, line, SETTINGS_COLUMNS, background);
}

static void settings_screen_draw_hint(void){

	if(settings_editing) settings_screen_print_row(SETTINGS_HINT_ROW, settings_hint_edit, sizeof(settings_hint_edit), 0x0400);
	else                 settings_screen_print_row(SETTINGS_HINT_ROW, settings_hint_select, sizeof(settings_hint_select), 0x0400);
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
		}else if(key & KEY_UP){
			value = (value + step > field->maximum) ? field->maximum : value + step;
		}else if(key & KEY_DOWN){
			value = (value - step < field->minimum) ? field->minimum : value - step;
		}
		*(field->value) = value;
		settings_screen_draw_item(settings_cursor);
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

/* --- 1. Custom mode ("Налаштований"): the 7th program of the menu --- */
struct manual_mode_settings{
	int32_t matrix_on_temperature;
	int32_t matrix_off_temperature;
	int32_t punch_on_temperature;
	int32_t punch_off_temperature;
	int32_t relay_delay;               // in steps of 100 ms (relay k_timer 100 ms)
};

static struct manual_mode_settings manual_mode = { 200, 205, 200, 205, 35 };   // relay 3.5 s
static uint8_t active_program;         // MENU_D200..MENU_MANUAL chosen in the menu, 0 - none since start

static const uint8_t manual_label_matrix_on[]  = {М,а,т,р,и,ц,я,' ',в,к,л,'.',' '};
static const uint8_t manual_label_matrix_off[] = {М,а,т,р,и,ц,я,' ',в,и,к,л,'.'};
static const uint8_t manual_label_punch_on[]   = {П,у,а,н,с,о,н,' ',в,к,л,'.',' '};
static const uint8_t manual_label_punch_off[]  = {П,у,а,н,с,о,н,' ',в,и,к,л,'.'};
static const uint8_t manual_label_relay[]      = {З,а,т,р,и,м,к,а,',',' ',с,' ',' '};

static const struct settings_field_description manual_fields[]={
	{ manual_label_matrix_on,  &manual_mode.matrix_on_temperature,  0, 500, 10, SETTINGS_FORMAT_DECIMAL },
	{ manual_label_matrix_off, &manual_mode.matrix_off_temperature, 0, 500, 10, SETTINGS_FORMAT_DECIMAL },
	{ manual_label_punch_on,   &manual_mode.punch_on_temperature,   0, 500, 10, SETTINGS_FORMAT_DECIMAL },
	{ manual_label_punch_off,  &manual_mode.punch_off_temperature,  0, 500, 10, SETTINGS_FORMAT_DECIMAL },
	{ manual_label_relay,      &manual_mode.relay_delay,            1, 600, 10, SETTINGS_FORMAT_TENTHS  },   // 0.1 .. 60.0 s
};

/* Custom mode values -> thermostats and relay (also when it is chosen in the program menu) */
static void manual_mode_apply(void){

	*matrix_thermostat.on_temp   = manual_mode.matrix_on_temperature;
	*matrix_thermostat.off_temp  = manual_mode.matrix_off_temperature;
	*punch_thermostat.on_temp    = manual_mode.punch_on_temperature;
	*punch_thermostat.off_temp   = manual_mode.punch_off_temperature;
	*push_pnevmocylindr.time_100ms = manual_mode.relay_delay;
	thermostat_init(&matrix_thermostat);
	thermostat_init(&punch_thermostat);
}

/* leaving the screen: when the custom mode is the active program, its new values work at once */
static void manual_mode_leave(void){

	if(active_program == MENU_MANUAL) manual_mode_apply();
}

static const struct settings_screen_description manual_settings={
	.screen = &Screen_manual, .fields = manual_fields,
	.field_count = sizeof(manual_fields)/sizeof(manual_fields[0]), .first_row = 2, .leave = manual_mode_leave,
};

/* --- 2. Thermocouple correction: added to the received temperature (see temperature_corrected) --- */
static int32_t correction_matrix, correction_punch;

static const uint8_t correction_label_matrix[] = {М,а,т,р,и,ц,я,',',' ','C',' ',' ',' '};
static const uint8_t correction_label_punch[]  = {П,у,а,н,с,о,н,',',' ','C',' ',' ',' '};

static const struct settings_field_description correction_fields[]={
	{ correction_label_matrix, &correction_matrix, -50, 50, 5, SETTINGS_FORMAT_SIGNED },
	{ correction_label_punch,  &correction_punch,  -50, 50, 5, SETTINGS_FORMAT_SIGNED },
};

static void correction_leave(void){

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

static const uint8_t can_label_node[]           = {'N','o','d','e','-','I','D',' ',' ',' ',' ',' ',' '};
static const uint8_t can_label_bitrate[]        = {Ш,в,и,д,к,'i',с,т,ь,' ',' ',' ',' '};
static const uint8_t can_label_matrix_id[]      = {'T',' ',м,а,т,р,'.',' ','I','D',' ',' ',' '};
static const uint8_t can_label_matrix_bit[]     = {'T',' ',м,а,т,р,'.',' ',б,'i',т,' ',' '};
static const uint8_t can_label_matrix_length[]  = {'T',' ',м,а,т,р,'.',' ',д,о,в,ж,'.'};
static const uint8_t can_label_punch_id[]       = {'T',' ',п,у,а,н,'.',' ','I','D',' ',' ',' '};
static const uint8_t can_label_punch_bit[]      = {'T',' ',п,у,а,н,'.',' ',б,'i',т,' ',' '};
static const uint8_t can_label_punch_length[]   = {'T',' ',п,у,а,н,'.',' ',д,о,в,ж,'.'};
static const uint8_t can_label_counter_id[]     = {Л,'i',ч,'i',л,ь,н,'.',' ','I','D',' ',' '};
static const uint8_t can_label_counter_bit[]    = {Л,'i',ч,'i',л,ь,н,'.',' ',б,'i',т,' '};
static const uint8_t can_label_cylinder_id[]    = {П,н,е,в,м,о,' ','I','D',' ',' ',' ',' '};
static const uint8_t can_label_cylinder_bit[]   = {П,н,е,в,м,о,' ',б,'i',т,' ',' ',' '};
static const uint8_t can_label_button_id[]      = {К,н,о,п,к,а,' ','I','D',' ',' ',' ',' '};
static const uint8_t can_label_button_bit[]     = {К,н,о,п,к,а,' ',б,'i',т,' ',' ',' '};
static const uint8_t can_label_mains_id[]       = {'2','3','0',В,' ','I','D',' ',' ',' ',' ',' ',' '};
static const uint8_t can_label_mains_bit[]      = {'2','3','0',В,' ',б,'i',т,' ',' ',' ',' ',' '};

static const struct settings_field_description can_fields[]={
	{ can_label_node,          &can_settings.node_id,       1, 127,   10,  SETTINGS_FORMAT_DECIMAL },
	{ can_label_bitrate,       &can_settings.bitrate,       0, 1,     1,   SETTINGS_FORMAT_BITRATE },
	{ can_label_matrix_id,     &can_settings.matrix_id,     1, 0x7FF, 0x10, SETTINGS_FORMAT_HEX    },
	{ can_label_matrix_bit,    &can_settings.matrix_bit,    0, 63,    8,   SETTINGS_FORMAT_DECIMAL },
	{ can_label_matrix_length, &can_settings.matrix_length, 1, 32,    4,   SETTINGS_FORMAT_DECIMAL },
	{ can_label_punch_id,      &can_settings.punch_id,      1, 0x7FF, 0x10, SETTINGS_FORMAT_HEX    },
	{ can_label_punch_bit,     &can_settings.punch_bit,     0, 63,    8,   SETTINGS_FORMAT_DECIMAL },
	{ can_label_punch_length,  &can_settings.punch_length,  1, 32,    4,   SETTINGS_FORMAT_DECIMAL },
	{ can_label_counter_id,    &can_settings.counter_id,    1, 0x7FF, 0x10, SETTINGS_FORMAT_HEX    },
	{ can_label_counter_bit,   &can_settings.counter_bit,   0, 63,    8,   SETTINGS_FORMAT_DECIMAL },
	{ can_label_cylinder_id,   &can_settings.cylinder_id,   1, 0x7FF, 0x10, SETTINGS_FORMAT_HEX    },
	{ can_label_cylinder_bit,  &can_settings.cylinder_bit,  0, 63,    8,   SETTINGS_FORMAT_DECIMAL },
	{ can_label_button_id,     &can_settings.button_id,     1, 0x7FF, 0x10, SETTINGS_FORMAT_HEX    },
	{ can_label_button_bit,    &can_settings.button_bit,    0, 63,    8,   SETTINGS_FORMAT_DECIMAL },
	{ can_label_mains_id,      &can_settings.mains_id,      1, 0x7FF, 0x10, SETTINGS_FORMAT_HEX    },
	{ can_label_mains_bit,     &can_settings.mains_bit,     0, 63,    8,   SETTINGS_FORMAT_DECIMAL },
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

static void can_settings_load(void){

	can_settings.node_id       = Stanok.node_id;
	can_settings.bitrate       = Stanok.can_speed ? 1 : 0;
	can_settings.matrix_id     = Stanok.id_matrix;
	can_settings.matrix_bit    = mask_first_bit(mask_read(Stanok.matrix_mask));
	can_settings.matrix_length = mask_length(mask_read(Stanok.matrix_mask));
	can_settings.punch_id      = Stanok.id_punch;
	can_settings.punch_bit     = mask_first_bit(mask_read(Stanok.punch_mask));
	can_settings.punch_length  = mask_length(mask_read(Stanok.punch_mask));
	can_settings.counter_id    = Stanok.id_counter;
	can_settings.counter_bit   = mask_first_bit(mask_read(Stanok.counter_mask));
	can_settings.cylinder_id   = Stanok.id_cylindr;
	can_settings.cylinder_bit  = mask_first_bit(mask_read(Stanok.cylindr_mask));
	can_settings.button_id     = Stanok.id_button;
	can_settings.button_bit    = mask_first_bit(mask_read(Stanok.button_mask));
	can_settings.mains_id      = Stanok.id_mains;
	can_settings.mains_bit     = mask_first_bit(mask_read(Stanok.mains_mask));
}

void panel_can_reconfigure(void);      // src/main.c: bit rate and receive filters from Stanok, CAN restarted
void panel_apply_node_id(void);        // below: CANopen identifiers from Stanok.node_id

static void can_settings_leave(void){

	struct Ram_to_Flash_block before = Stanok;

	Stanok.node_id   = (uint8_t)can_settings.node_id;
	Stanok.can_speed = (uint8_t)can_settings.bitrate;
	Stanok.id_matrix = can_settings.matrix_id;
	mask_write(Stanok.matrix_mask, mask_field(can_settings.matrix_bit, can_settings.matrix_length));
	Stanok.bit_offset[0] = (uint8_t)can_settings.matrix_bit;
	Stanok.id_punch  = can_settings.punch_id;
	mask_write(Stanok.punch_mask, mask_field(can_settings.punch_bit, can_settings.punch_length));
	Stanok.bit_offset[1] = (uint8_t)can_settings.punch_bit;
	Stanok.id_counter = can_settings.counter_id;
	mask_write(Stanok.counter_mask, mask_field(can_settings.counter_bit, 1));
	Stanok.id_cylindr = can_settings.cylinder_id;
	mask_write(Stanok.cylindr_mask, mask_field(can_settings.cylinder_bit, 1));
	Stanok.id_button  = can_settings.button_id;
	mask_write(Stanok.button_mask, mask_field(can_settings.button_bit, 1));
	Stanok.id_mains   = can_settings.mains_id;
	mask_write(Stanok.mains_mask, mask_field(can_settings.mains_bit, 1));

	if(memcmp(&before, &Stanok, sizeof(Stanok)) != 0){
		panel_apply_node_id();                     // CANopen identifiers from the new node-ID
		panel_can_reconfigure();                   // bit rate and receive filters
		temperature_timeout_restart();             // a new temperature source gets a full timeout
	}
}

static const struct settings_screen_description can_panel_settings_description={
	.screen = &Screen_can_settings, .fields = can_fields,
	.field_count = sizeof(can_fields)/sizeof(can_fields[0]), .first_row = 1, .leave = can_settings_leave,
};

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
			settings_screen_open(panel, &manual_settings);
			break;
		}
		if(Menu_gcursor.current_widget == MENU_SETTINGS_THERMOCOUPLE){
			correction_matrix = Stanok.correct_temp_matrix;
			correction_punch  = Stanok.correct_temp_punch;
			settings_screen_open(panel, &correction_settings);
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

		  switch (Menu_gcursor.current_widget){

		  	  case MENU_D200 :

		  		*matrix_thermostat.on_temp = 200;
		  		*matrix_thermostat.off_temp = 205;
		  		*punch_thermostat.on_temp = 200;
		  		*punch_thermostat.off_temp = 205;
		  		*push_pnevmocylindr.time_100ms = 35;   // 3.5 s
		  		stat |= INIT_TEMP;
		  		break;

		  	  case MENU_D275 :

			  	*matrix_thermostat.on_temp = 200;
			  	*matrix_thermostat.off_temp = 205;
			  	*punch_thermostat.on_temp = 200;
			  	*punch_thermostat.off_temp = 205;
			  	*push_pnevmocylindr.time_100ms = 40;   // 4.0 s
			  	stat |= INIT_TEMP;
			  break;

		  	  case MENU_D300 :

				*matrix_thermostat.on_temp = 200;
				*matrix_thermostat.off_temp = 205;
				*punch_thermostat.on_temp = 200;
				*punch_thermostat.off_temp = 205;
				*push_pnevmocylindr.time_100ms = 50;   // 5.0 s
				stat |= INIT_TEMP;

		  		  break;

		  	  case MENU_D370 :
				  *matrix_thermostat.on_temp = 200;
				  *matrix_thermostat.off_temp = 205;
				  *punch_thermostat.on_temp = 200;
				  *punch_thermostat.off_temp = 205;
				  *push_pnevmocylindr.time_100ms = 75;   // 7.5 s
				  stat |= INIT_TEMP;
		  		  break;

		  	  case MENU_R220 :

				  *matrix_thermostat.on_temp = 200;
				  *matrix_thermostat.off_temp = 205;
				  *punch_thermostat.on_temp = 200;
				  *punch_thermostat.off_temp = 205;
				  *push_pnevmocylindr.time_100ms = 30;   // 3.0 s
				  stat |= INIT_TEMP;

		  		  break;
		  	  case MENU_L200x140 :

		  		  *matrix_thermostat.on_temp = 190;
				  *matrix_thermostat.off_temp = 200;
				  *punch_thermostat.on_temp = 190;
				  *punch_thermostat.off_temp = 200;
				  *push_pnevmocylindr.time_100ms = 25;   // 2.5 s
				  stat |= INIT_TEMP;

				  break;
		  	  case MENU_MANUAL:
				  manual_mode_apply();
				  stat |= INIT_TEMP;
		  		  break;
		  	  case MENU_SAVE_EXIT:                    // NVS is the next step: for now the same as "Вийти"
		  	 //break;
		  	 //case MENU_EXIT:break;
		  	 default:
		  		 break;
		  };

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
}

uint32_t panel_early_init(void){

	FLASH->ACR |= FLASH_ACR_PRFTBE;    // enable the flash prefetch buffer explicitly (Zephyr enables it by default anyway), as in the CMSIS version

	RCC->AHBENR |= RCC_AHBENR_GPIOAEN | RCC_AHBENR_GPIOBEN;

	GPIOA->MODER |= 0x5555;    GPIOA->OSPEEDR |= 0xFFFF;    // PA0..PA7 - TFT data bus; PA8..PA10 stay inputs (no shift register on the board)
	GPIOB->MODER |= 0x5540;    GPIOB->OSPEEDR |= 0xFFD5;
	GPIOB->BSRR = tft_RD|tft_WR|tft_RS|tft_CS|tft_RST;

	default_load_ram((void*)&Stanok,(void*)&defStanok,sizeof(Stanok));

	panel_apply_node_id();             // CANopen ids from Stanok.node_id

	return can_speed ? 1000000 : 500000;
}

/* IDs for the receive filters (NMT and objects from the settings), without duplicates */
uint32_t panel_rx_ids(uint32_t *ids, uint32_t max){
	const uint32_t cand[] = { 0, Stanok.id_matrix, Stanok.id_punch, Stanok.id_counter,
				  Stanok.id_cylindr, Stanok.id_button };
	uint32_t n = 0;
	for(uint32_t i = 0; i < sizeof(cand)/sizeof(cand[0]); i++){
		uint32_t dup = 0;
		for(uint32_t k = 0; k < n; k++) if(ids[k] == cand[i]) dup = 1;
		if(!dup && n < max) ids[n++] = cand[i];
	}
	return n;
}

void Error_Handler(void){ while(1){} }
