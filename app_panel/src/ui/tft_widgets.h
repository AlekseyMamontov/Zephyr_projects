/*
 * tft_widgets.h
 *
 *  Created on: Jan 11, 2024
 *      Author: Oleksii
 *
 *
    struct tft_widget {

	uint16_t 			status;
	struct tft_window*  window;
	uint8_t**			text_block;
	uint8_t*   			code_block;
	void *				data;
	void				(*func)(void* data);

};
 *
 *
 */

#ifndef INC_TFT_WIDGETS_H_
#define INC_TFT_WIDGETS_H_

struct tft_window Panel_win={

	.image_x0 = 0,
	.image_y0 = 0,
	.image_x1 = 0x13F,
	.image_y1 = 0x1dF,
	.cursor_x = 0,
	.cursor_y = 0,
	.color_font = color_WHITE,
	.color_background = color_BLACK,
	.font = console18pt,

};

uint8_t text[]={0};
struct TFT_panel TFT_CAN_module;
const struct tft_screen Screen1;
const struct tft_screen Screen_gm;
const struct tft_screen Screen2;
const struct tft_screen Screen3;
const struct tft_screen Screen_terminal;
const struct tft_screen Screen_manual;
const struct tft_screen Screen_correction;
const struct tft_screen Screen_can_settings;
const struct tft_screen Screen_can_outputs;
const struct tft_screen Screen_sdo;

//////////////////////////////////// SCREEN 1 ////////////////////////////////////

struct tft_window Screen1_win={

	.image_x0 = 0,
	.image_y0 = 0,
	.image_x1 = 0x13F,
	.image_y1 = 0x1dF,
	.cursor_x = 0,
	.cursor_y = 0,
	.color_font = color_WHITE,
	.color_background = color_BLACK,
	.font = console18pt,

};

/*------------------------------- Widget Matrix -------------------------------------*/
/* the frame is a macro: the same in both languages, only the title differs (language table in panel.c) */
/* colours as arguments: the grey variant is shown while there is no temperature (frame_state_select in panel.c) */
#define MATRIX_CODE_BLOCK_FRAME(block_name, frame_high, frame_low, text_high, text_low, ...) \
const static uint8_t block_name[]={ \
		fSET_font_color(0xFF,0xFF), \
		fSET_font18pt, \
		fSET_cursorXY(8,0),fSET_SYMVOL(frame_high,frame_low,0xA3), \
		fSAVE_background,fSET_background(frame_high,frame_low),__VA_ARGS__,fLOAD_background, \
		fSET_SYMVOL(frame_high,frame_low,0xA4), \
		fSET_font_color(text_high,text_low), \
		fSET_cursorXY(8,1),fSET_SYMVOL(frame_high,frame_low,0xA6),fSET_cursorX(19),fSET_SYMVOL(frame_high,frame_low,0xA5), \
		fSET_cursorXY(8,2),fSET_SYMVOL(frame_high,frame_low,0xA6),fSET_cursorX(19),fSET_SYMVOL(frame_high,frame_low,0xA5), \
		fSET_cursorXY(8,3),fSET_SYMVOL(frame_high,frame_low,0xA6),fSET_cursorX(19),fSET_SYMVOL(frame_high,frame_low,0xA5), \
		fSET_cursorXY(8,4),fSET_SYMVOL(frame_high,frame_low,0xA6),' ','o','n',':',fCALL_Widget_block(1),fSET_cursorX(17),0xad,0xd1,fSET_SYMVOL(frame_high,frame_low,0xA5), \
		fSET_cursorXY(8,5),fSET_SYMVOL(frame_high,frame_low,0xA6),'o','f','f',':',fCALL_Widget_block(2),fSET_cursorX(17),0xad,0xd1,fSET_SYMVOL(frame_high,frame_low,0xA5), \
		fSET_cursorXY(8,6),fSAVE_color_font,fSET_font_color(frame_high,frame_low),0x9E,0x9C,0x9C,0x9C,0x9C,0x9C,0x9C,0x9C,0x9C,0x9C,0x9C,0x9d,fLOAD_color_font, \
		fSET_font_color(0xFF,0xFF), \
		0,0,0 \
}
MATRIX_CODE_BLOCK_FRAME(Matrix_code_block,              0xF8,0x00, 0xFF,0xFF, 0x20,0x20,М,а,т,р,и,ц,я,0x20);
MATRIX_CODE_BLOCK_FRAME(Matrix_code_block_english,      0xF8,0x00, 0xFF,0xFF, ' ',' ','M','a','t','r','i','x',' ',' ');
MATRIX_CODE_BLOCK_FRAME(Matrix_code_block_grey,         0x84,0x10, 0x84,0x10, 0x20,0x20,М,а,т,р,и,ц,я,0x20);
MATRIX_CODE_BLOCK_FRAME(Matrix_code_block_english_grey, 0x84,0x10, 0x84,0x10, ' ',' ','M','a','t','r','i','x',' ',' ');
#define MATRIX_BUILD 0
struct tft_widget
w_matrix={
	.status = 0x01,
	.window = &Screen1_win,
	.text_block = NULL,
	.code_block = Matrix_code_block,
	.data = NULL,
	.func = NULL,
};
#define MATRIX_ON 1
uint8_t matrix_on[]={fSET_cursorXY(13,4),0x20,0x32,0x30,0x30,0,0};
struct tft_widget
w_matrix_on={
	.status = 0x00,
	.window = &Screen1_win,
	.text_block = NULL,
	.code_block = matrix_on,
	.data = NULL,
	.func = NULL,
};
#define MATRIX_OFF 2
uint8_t matrix_off[]={fSET_cursorXY(13,5),0x20,0x32,0x30,0x33,0,0};
struct tft_widget
w_matrix_off={
	.status = 0x00,
	.window = &Screen1_win,
	.text_block = NULL,
	.code_block = matrix_off,
	.data = NULL,
	.func = NULL,
};
struct tft_window
win_matrix_temp={
	.image_x0 = 180,
	.image_y0 = 35,
	.image_x1 = 0x13F,
	.image_y1 = 0x1dF,
	.cursor_x = 0,
	.cursor_y = 0,
	.color_font = color_WHITE,
	.color_background = color_BLACK,
	.font = number32pt,
};
#define MATRIX_TEMPERATURE 3
uint8_t matrix_temp[]={fSET_cursorXY(0,0),0x20,0x20,0x30,0,0};
uint8_t matrix_temp_old[]={0x20,0x20,0x30,0,0};
struct
w_data_to_char matrix_data={
	.data = TEMP_NO_DATA,
	.len = 3,
	.new_char = (matrix_temp+4),
	.old_char = matrix_temp_old,
	.panel = &TFT_CAN_module,
	.num_widget = MATRIX_TEMPERATURE,
};
struct tft_widget
w_matrix_temp={
	.status = 0x01,
	.window = &win_matrix_temp,
	.text_block = NULL,
	.code_block = matrix_temp,
	.data = (void*)&matrix_data,
	.func = widget_print_temp,
};



/*--------------------------------- Widget Punch ------------------------------------------------*/

/* the frame is a macro: the same in both languages, only the title differs (language table in panel.c) */
/* colours as arguments: the grey variant is shown while there is no temperature (frame_state_select in panel.c) */
#define PUNCH_CODE_BLOCK_FRAME(block_name, frame_high, frame_low, text_high, text_low, ...) \
const static uint8_t block_name[]={ \
		fSET_font_color(0xFF,0xFF), \
		fSET_cursorXY(8,7),fSET_SYMVOL(frame_high,frame_low,0xA3), \
		fSAVE_background,fSET_background(frame_high,frame_low),__VA_ARGS__,fLOAD_background, \
		fSET_SYMVOL(frame_high,frame_low,0xA4), \
		fSET_font_color(text_high,text_low), \
		fSET_cursorXY(8,8),fSET_SYMVOL(frame_high,frame_low,0xA6),fSET_cursorX(19),fSET_SYMVOL(frame_high,frame_low,0xA5), \
		fSET_cursorXY(8,9),fSET_SYMVOL(frame_high,frame_low,0xA6),fSET_cursorX(19),fSET_SYMVOL(frame_high,frame_low,0xA5), \
		fSET_cursorXY(8,10),fSET_SYMVOL(frame_high,frame_low,0xA6),fSET_cursorX(19),fSET_SYMVOL(frame_high,frame_low,0xA5), \
		fSET_cursorXY(8,11),fSET_SYMVOL(frame_high,frame_low,0xA6),' ','o','n',':',fCALL_Widget_block(5),fSET_cursorX(17),0xad,0xd1,fSET_SYMVOL(frame_high,frame_low,0xA5), \
		fSET_cursorXY(8,12),fSET_SYMVOL(frame_high,frame_low,0xA6),'o','f','f',':',fCALL_Widget_block(6),fSET_cursorX(17),0xad,0xd1,fSET_SYMVOL(frame_high,frame_low,0xA5), \
		fSET_cursorXY(8,13),fSAVE_color_font,fSET_font_color(frame_high,frame_low),0x9E,0x9C,0x9C,0x9C,0x9C,0x9C,0x9C,0x9C,0x9C,0x9C,0x9C,0x9d,fLOAD_color_font, \
		fSET_font_color(0xFF,0xFF), \
		0,0,0 \
}
PUNCH_CODE_BLOCK_FRAME(Punch_code_block,              0x04,0x00, 0xFF,0xFF, 0x20,0x20,П,у,а,н,с,о,н,0x20);
PUNCH_CODE_BLOCK_FRAME(Punch_code_block_english,      0x04,0x00, 0xFF,0xFF, ' ',' ','P','u','n','c','h',' ',' ',' ');
PUNCH_CODE_BLOCK_FRAME(Punch_code_block_grey,         0x84,0x10, 0x84,0x10, 0x20,0x20,П,у,а,н,с,о,н,0x20);
PUNCH_CODE_BLOCK_FRAME(Punch_code_block_english_grey, 0x84,0x10, 0x84,0x10, ' ',' ','P','u','n','c','h',' ',' ',' ');
#define PUNCH_BUILD 4
struct tft_widget
w_punch={
	.status = 0x01,
	.window = &Screen1_win,
	.text_block = NULL,
	.code_block = Punch_code_block,
	.data = NULL,
	.func = NULL,
};
#define PUNCH_ON 5
uint8_t punch_on[]={fSET_cursorXY(13,11),0x20,0x32,0x30,0x30,0,0};
struct tft_widget
w_punch_on={
	.status = 0x001,
	.window = &Screen1_win,
	.text_block = NULL,
	.code_block = punch_on,
	.data = NULL,
	.func = NULL,
};
#define PUNCH_OFF 6
uint8_t punch_off[]={fSET_cursorXY(13,12),0x20,0x32,0x30,0x034,0,0};
struct tft_widget
w_punch_off={
	.status = 0x00,
	.window = &Screen1_win,
	.text_block = NULL,
	.code_block = punch_off,
	.data = NULL,
	.func = NULL,
};
struct tft_window
Win_punch_temp={
	.image_x0 = 180,
	.image_y0 = 205,
	.image_x1 = 0x13F,
	.image_y1 = 0x1dF,
	.cursor_x = 0,
	.cursor_y = 0,
	.color_font = color_WHITE,
	.color_background = color_BLACK,
	.font = number32pt,
};
#define PUNCH_TEMPERATURE 7
uint8_t punch_temp[]={fSET_cursorXY(0,0),0x20,0x20,0x30,0,0};
uint8_t punch_temp_old[]={0x20,0x20,0x30,0,0};
struct w_data_to_char
punch_data={
	.status = 0,
	.data = TEMP_NO_DATA,
	.len = 3,
	.new_char = (punch_temp+4),
	.old_char = punch_temp_old,
	.panel = &TFT_CAN_module,
	.num_widget = PUNCH_TEMPERATURE,
};
struct tft_widget
w_punch_temp={
	.status = 0x01,
	.window = &Win_punch_temp,
	.text_block = NULL,
	.code_block = punch_temp,
	.data = (void*)&punch_data,
	.func = widget_print_temp,
};


/*-------------------------------------  Widget COUNTER ------------------------------------------------*/

/* the frame is a macro: the same in both languages, only the title differs (language table in panel.c) */
#define PR_COUNTER_CODE_BLOCK_FRAME(block_name, ...) \
const static uint8_t block_name[]={ \
		fSET_cursorXY(0,14),fSET_SYMVOL(0x00,0x1F,0xA3), \
		fSAVE_background,fSET_background(0x00,0x1F),__VA_ARGS__,fLOAD_background, \
		fSET_SYMVOL(0x00,0x1f,0xA4), \
		fSET_cursorXY(0,15),fSET_SYMVOL(0x00,0x1f,0xA6),fSET_cursorX(19),fSET_SYMVOL(0x00,0x1f,0xA5), \
		fSET_cursorXY(0,16),fSET_SYMVOL(0x00,0x1f,0xA6),fSET_cursorX(19),fSET_SYMVOL(0x00,0x1f,0xA5), \
		fSET_cursorXY(0,17),fSAVE_color_font,fSET_font_color(0x00,0x1f), \
		0x9E,0x9C,0x9C,0x9C,0x9C,0x9C,0x9C,0x9C,0x9C,0x9C,0x9C,0x9C,0x9C,0x9C,0x9C,0x9C,0x9C,0x9C,0x9C,0x9d,fLOAD_color_font, \
		0,0,0 \
}
PR_COUNTER_CODE_BLOCK_FRAME(Pr_Counter_code_block, 0x20,0x20,0x20,0x20,0x20,В,и,р,о,б,'i',в,0x20,0x20,0x20,0x20,0x20,0x20);
PR_COUNTER_CODE_BLOCK_FRAME(Pr_Counter_code_block_english, ' ',' ',' ',' ',' ','P','r','o','d','u','c','t','s',' ',' ',' ',' ',' ');
#define COUNTER_BUILD 8
struct tft_widget
w_product_counter={
	.status = 0x01,
	.window = &Screen1_win,
	.text_block = NULL,
	.code_block = Pr_Counter_code_block,
	.data = NULL,
	.func = NULL,
};
struct tft_window
Win_product_counter={
	.image_x0 = 8,
	.image_y0 = 366,
	.image_x1 = 0x13F,
	.image_y1 = 0x1dF,
	.cursor_x = 0,
	.cursor_y = 0,
	.color_font = color_WHITE,
	.color_background = color_BLACK,
	.font = number32pt,
};
#define COUNTER_DATA 9
uint8_t product_counter[]={fSET_cursorXY(0,0),0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x30,0,0};
uint8_t product_counter_old[]={0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x30,0,0};
struct w_data_to_char
counter_data={
	.data = 0,
	.len = 9,
	.new_char = (product_counter+4),
	.old_char = product_counter_old,
	.panel = &TFT_CAN_module,
	.num_widget = COUNTER_DATA,
};
struct tft_widget
w_counter_data ={
	.status = 0x01,
	.window = &Win_product_counter,
	.text_block = NULL,
	.code_block = product_counter,
	.data = (void*)&counter_data,
	.func = widget_print_data,
};


/*--------------------------------- Widget Info ------------------------------------------------*/


/* the frame is a macro: the same in both languages, only the title differs (language table in panel.c) */
#define INFO_CODE_BLOCK_FRAME(block_name, ...) \
const static uint8_t block_name[]={ \
		fSET_cursorXY(1,0),fSET_SYMVOL(0xEB,0xC0,0xA3), \
		fSAVE_background,fSET_background(0xEB,0xC0),__VA_ARGS__,fLOAD_background, \
		fSET_SYMVOL(0xEB,0xC0,0xA4), \
		fSET_cursorXY(1,1),fSET_SYMVOL(0xEB,0xC0,0xA6),fSET_cursorX(6),fSET_SYMVOL(0xEB,0xC0,0xA5), \
		fSET_cursorXY(1,2),fSET_SYMVOL(0xEB,0xC0,0xA6),fSET_cursorX(6),fSET_SYMVOL(0xEB,0xC0,0xA5), \
		fSET_cursorXY(1,3),fSET_SYMVOL(0xEB,0xC0,0xA6),fSET_cursorX(6),fSET_SYMVOL(0xEB,0xC0,0xA5), \
		fSET_cursorXY(1,4),fSET_SYMVOL(0xEB,0xC0,0xA6),fSET_cursorX(6),fSET_SYMVOL(0xEB,0xC0,0xA5), \
		fSET_cursorXY(1,5),fSET_SYMVOL(0xEB,0xC0,0xA6),fSET_cursorX(6),fSET_SYMVOL(0xEB,0xC0,0xA5), \
		fSET_cursorXY(1,6),fSET_SYMVOL(0xEB,0xC0,0xA6),fSET_cursorX(6),fSET_SYMVOL(0xEB,0xC0,0xA5), \
		fSET_cursorXY(1,7),fSET_SYMVOL(0xEB,0xC0,0xA6),fSET_cursorX(6),fSET_SYMVOL(0xEB,0xC0,0xA5), \
		fSET_cursorXY(1,8),fSET_SYMVOL(0xEB,0xC0,0xA6),fSET_cursorX(6),fSET_SYMVOL(0xEB,0xC0,0xA5), \
		fSET_cursorXY(1,9),fSET_SYMVOL(0xEB,0xC0,0xA6),fSET_cursorX(6),fSET_SYMVOL(0xEB,0xC0,0xA5), \
		fSET_cursorXY(1,10),fSET_SYMVOL(0xEB,0xC0,0xA6),fSET_cursorX(6),fSET_SYMVOL(0xEB,0xC0,0xA5), \
		fSET_cursorXY(1,11),fSET_SYMVOL(0xEB,0xC0,0xA6),fSET_cursorX(6),fSET_SYMVOL(0xEB,0xC0,0xA5), \
		fSET_cursorXY(1,12),fSET_SYMVOL(0xEB,0xC0,0xA6),fSET_cursorX(6),fSET_SYMVOL(0xEB,0xC0,0xA5), \
		fSET_cursorXY(1,13),fSAVE_color_font,fSET_font_color(0xEB,0xC0),0x9E,0x9C,0x9C,0x9C,0x9C,0x9d,fLOAD_color_font, \
		0,0,0 \
}
INFO_CODE_BLOCK_FRAME(info_code_block, 'I',н,ф,о);
INFO_CODE_BLOCK_FRAME(info_code_block_english, 'I','n','f','o');
#define INFO_BUILD 10
struct tft_widget
w_info_block={
	.status = 0x01,
	.window = &Screen1_win,
	.text_block = NULL,
	.code_block = info_code_block,
	.data = NULL,
	.func = NULL,
};


/*------------------------------------ Widget MENU ----------------------------------------------*/


const static uint8_t
screen1_menu_code[]={
		//1
		fSET_cursorXY(0,19),fSAVE_background,fSET_background(0x01,0x28),
		// " OK Меню  ↑Term ↓can": the three keys and what they open (0x98 up arrow, 0x97 down arrow)
		0x20,'O','K',0x20,М,е,н,ю,0x20,0x20,0x98,'T','e','r','m',0x20,0x97,'c','a','n',fLOAD_background,
		0,0,0
};
#define MENU_BUILD 11
struct tft_widget
w_widget_menu0={
	.status = 0x01,
	.window = &Screen1_win,
	.text_block = NULL,
	.code_block = screen1_menu_code,
	.data = NULL,
	.func = NULL,
};

/*------------------------------------ Widget NO CAN CONNECT ------------------------------------*/
// the same 20 cells as the menu line: white text on a red background fully replaces the key hints
const static uint8_t
screen1_nocan_code[]={
		fSET_cursorXY(0,19),fSAVE_background,fSET_background(0xF8,0x00),
		0x20,'n','o',0x20,'c','a','n',0x20,'c','o','n','n','e','c','t',0x20,0x20,0x20,0x20,0x20,
		fLOAD_background,
		0,0,0
};
#define NOCAN_BUILD 16
struct tft_widget
w_widget_nocan={
	.status = 0x01,
	.window = &Screen1_win,
	.text_block = NULL,
	.code_block = screen1_nocan_code,
	.data = NULL,
	.func = NULL,
};

//---------------------------------- Cylinder_block --------------------------------------//

struct tft_sprite cylinder_off={
	.x = 48,
	.y = 40,
	.width = 32,
	.height= 62,
	.pixeldata = cyl_off,
};
struct tft_sprite cylinder_on={
	.x = 48,
	.y = 40,
	.width = 32,
	.height= 62,
	.pixeldata = cyl_on,
};
const struct tft_sprite* cylindr_image[2]={
	&cylinder_off,
	&cylinder_on,
};

#define CYLINDR_BUILD 12
static uint8_t screen1_cylindr_code[]={fIMAGE_RGB565(0),0,0};

struct animation_image
w_cylindr_animation={
	.status = 0x01,
	.current_sprite = screen1_cylindr_code + 2,
	.new_data = 0,
	.old_data = 1,
	.panel = &TFT_CAN_module,
	.num_widget = CYLINDR_BUILD,
};
struct tft_widget
w_cylindr ={

	.status = 0x01,
	.window = &Screen1_win,
	.image_block = cylindr_image,
	.n_images = sizeof(cylindr_image)/sizeof(cylindr_image[0]),
	.text_block = NULL,
	.code_block = screen1_cylindr_code,
	.data = (void*) &w_cylindr_animation,
	.func = widget_sprite_on_off,

};

//------------------------------------ 220V_block -------------------------------//
#define STATUS_220V 13

struct tft_window win_V220={

	.image_x0 = 48,
	.image_y0 = 190,
	.image_x1 = 0x13F,
	.image_y1 = 0x1dF,
	.cursor_x = 0,
	.cursor_y = 0,
	.color_font = color_GRAY,
	.color_background = color_BLACK,
	.font = number32pt,
};
static uint8_t
screen1_220v_off[]={fSET_cursorXY(0,0),fSET_font_color(0x84,0x10),0x3A,0,0},
screen1_220V_on[]= {fSET_cursorXY(0,0),fSET_font_color(0xFF,0xE0),0x3A,0,0};
uint8_t* screen1_220V_animation[]={screen1_220v_off,screen1_220V_on};

struct change_txt txt_220V ={
		.panel = &TFT_CAN_module,
		.data = 0,
		.txt_block = screen1_220V_animation,
		.n_txt_block = sizeof(screen1_220V_animation)/sizeof(screen1_220V_animation[0]),
		.num_widget = STATUS_220V,
};

struct tft_widget
w_V220={
	.status = 0x01,
	.window = &win_V220,
	.text_block = NULL,
	.code_block = screen1_220v_off,
	.data = (void*) &txt_220V,
	.func = widget_txt_change,
};

//------------------------------------ Button  -------------------------------//

#define BUTTON 14

struct tft_window Button_win={

	.image_x0 = 48,
	.image_y0 = 120,
	.image_x1 = 0x13F,
	.image_y1 = 0x1dF,
	.cursor_x = 0,
	.cursor_y = 0,
	.color_font = color_GRAY,
	.color_background = color_BLACK,
	.font = number32pt,
};

static uint8_t
screen1_button_off[]={fSET_cursorXY(0,0),fSET_font_color(0x84,0x10),0x3B,0,0},
screen1_button_on[]= {fSET_cursorXY(0,0),fSET_font_color(0xFF,0xE0),0x3C,0,0};
uint8_t* screen1_button_animation[]={screen1_button_off,screen1_button_on};

struct change_txt txt_button ={
		.panel = &TFT_CAN_module,
		.data = 0,
		.txt_block = screen1_button_animation,
		.n_txt_block = sizeof(screen1_button_animation)/sizeof(screen1_button_animation[0]),
		.num_widget = BUTTON,
};

struct tft_widget
w_button={
	.status = 0x01,
	.window = &Button_win,
	.text_block = NULL,
	.code_block = screen1_button_off,
	.data = (void*) &txt_button,
	.func = widget_txt_change,
};

//------------------------------------ Sensors  -------------------------------//

#define ERROR_TFT 15

struct tft_window Sensor_win={

	.image_x0 = 48,
	.image_y0 = 250,
	.image_x1 = 0x13F,
	.image_y1 = 0x1dF,
	.cursor_x = 0,
	.cursor_y = 0,
	.color_font = color_GRAY,
	.color_background = color_BLACK,
	.font = number32pt,

};
static uint8_t
screen1_ERR_off[]={fSET_cursorXY(0,0),fSET_font_color(0x84,0x10),0x3F,0,0},
screen1_ERR_on[]={fSET_cursorXY(0,0),fSET_font_color(0xFF,0xE0),0x3F,0,0};   // yellow: flood on the bus (panel.c, can_flood_report)

struct simple_txt n1_sensor={

		.panel = &TFT_CAN_module,
		.num_widget = ERROR_TFT,

};

struct tft_widget
W_ErrorTFT={
	.status = 0x01,
	.window = &Sensor_win,
	.text_block = NULL,
	.code_block = screen1_ERR_off,
	.data = (void*)&n1_sensor,
	.func = widget_txt_simple,
};



//-------------------------- Block_Object ----------------------------//

static struct tft_widget* const Screen_1_widgets[]={

		&w_matrix,			// MATRIX_BUILD 0
		&w_matrix_on,   	// MATRIX_ON 1
		&w_matrix_off,  	// MATRIX_OFF 2
		&w_matrix_temp, 	// MATRIX_TEMPERATURE 3

		&w_punch,       	// PUNCH_BUILD 4
		&w_punch_on,		// PUNCH_ON 5
		&w_punch_off,		// PUNCH_OFF 6
		&w_punch_temp,		// PUNCH_TEMPERATURE 7

		&w_product_counter, // COUNTER_BUILD 8
		&w_counter_data,    // COUNTER_DATA 9

		&w_info_block,      // INFO_BUILD 10
		&w_widget_menu0,	// MENU_BUILD 11
		&w_cylindr,  		// CYLINDR_BUILD 12
		&w_V220,			// 13 220V
		&w_button,			// BUTTON 14
		&W_ErrorTFT,		// SENSOR 15
		&w_widget_nocan		// NOCAN_BUILD 16: message instead of the menu line (drawn from main)
};

uint8_t screen1_build[]={0,3,4,7,8,9,10,11,12,13,14,15};
uint8_t screen1_dynamic[]={3,7,9,12,1,2,5,6,14};

void Screen1_keys(struct TFT_panel* tft);

const struct tft_screen
Screen1={

	    .widgets = Screen_1_widgets,
		.n_widgets = sizeof(Screen_1_widgets)/sizeof(Screen_1_widgets[0]),
	    .build_widgets = screen1_build,			 // number
	    .n_build_widgets = sizeof(screen1_build),
	    .dynamic_widgets = screen1_dynamic, 		 // number widgets
	    .n_dynamic_widgets =sizeof(screen1_dynamic),
		.func_keys = Screen1_keys,
	    .next = &Screen_gm,
	    .prev = NULL,

};




////////////////////////////////////////// SCREEN 2 /////////////////////////////////////////////

struct tft_window Screen_gwin={

	.image_x0 = 0,
	.image_y0 = 0,
	.image_x1 = 0x13F,
	.image_y1 = 0x1dF,
	.cursor_x = 0,
	.cursor_y = 0,
	.color_font = color_WHITE,
	.color_background = 0x0003,
	.font = console18pt,

};
struct tft_window Screen_gwin_activ={

	.image_x0 = 0,
	.image_y0 = 0,
	.image_x1 = 0x13F,
	.image_y1 = 0x1dF,
	.cursor_x = 0,
	.cursor_y = 0,
	.color_font = color_WHITE,
	.color_background = color_BLUE,
	.font = console18pt,

};
/*-------------------------- Widget General MENU ----------------------------------*/

const static

uint8_t MENU_general[]={

		fSET_font18pt,fSAVE_background,fSET_background(0x04,0x00),
		fSET_cursorXY(0,0) ,' ',П,р,о,г,р,а,м,а,' ',в,е,р,с,т,а,т,а,' ',' ',
		fSET_cursorXY(0,10),' ',Н,а,л,а,ш,т,у,в,а,н,н,я,' ',' ',' ',' ',' ',' ',' ',
		fLOAD_background,
		0,0,0
};

struct Menu_block Menu_gcursor={

		.panel =     &TFT_CAN_module,
		.off_block = &Screen_gwin,
		.on_block =  &Screen_gwin_activ,
		.current_widget = 1,
		.new_widget = 1,

};



#define INFO_MENU 0
struct tft_widget
w_gmenu={
	.status = 0x01,
	.window = &Screen_gwin,
	.text_block = NULL,
	.code_block = MENU_general,
	.data = &Menu_gcursor,
	.func = widget_menu_type1,
};






// Activated program menu

#define MENU_D200 1
const static uint8_t MENU_strD200[]={fSET_cursorXY(0,2),' ',Т,а,р,'i',л,к,а,' ','D','2','0','0',' ',' ',' ',' ',' ',' ',' ',0,0};// Plate D200
const static uint8_t MENU_strD200_english[]={fSET_cursorXY(0,2),' ','P','l','a','t','e',' ','D','2','0','0',' ',' ',' ',' ',' ',' ',' ',' ',' ',0,0};
struct tft_widget w_strD200={
	.status = 0x01,
	.window = &Screen_gwin,
	.text_block = NULL,
	.code_block = MENU_strD200,
	.data = NULL,
	.func = widget_txt_simple,
};

#define MENU_D275 2
const static uint8_t MENU_strD275[]={fSET_cursorXY(0,3),' ',Т,а,р,'i',л,к,а,' ','D','2','7','5',' ',' ',' ',' ',' ',' ',' ',0,0};// Plate D200
const static uint8_t MENU_strD275_english[]={fSET_cursorXY(0,3),' ','P','l','a','t','e',' ','D','2','7','5',' ',' ',' ',' ',' ',' ',' ',' ',' ',0,0};
struct tft_widget w_strD275={
	.status = 0x01,
	.window = &Screen_gwin,
	.text_block = NULL,
	.code_block = MENU_strD275,
	.data = NULL,
	.func = widget_txt_simple,
};
#define MENU_D300 3
const static uint8_t MENU_strD300[]={fSET_cursorXY(0,4),' ',Т,а,р,'i',л,к,а,' ','D','3','0','0',' ',' ',' ',' ',' ',' ',' ',0,0};// Plate D200
const static uint8_t MENU_strD300_english[]={fSET_cursorXY(0,4),' ','P','l','a','t','e',' ','D','3','0','0',' ',' ',' ',' ',' ',' ',' ',' ',' ',0,0};
struct tft_widget w_strD300={
	.status = 0x01,
	.window = &Screen_gwin,
	.text_block = NULL,
	.code_block = MENU_strD300,
	.data = NULL,
	.func = widget_txt_simple,
};

#define MENU_D370 4
const static uint8_t MENU_strD370[]={fSET_cursorXY(0,5),' ',Т,а,р,'i',л,к,а,' ','D','3','7','0',' ',' ',' ',' ',' ',' ',' ',0,0};// Plate D200
const static uint8_t MENU_strD370_english[]={fSET_cursorXY(0,5),' ','P','l','a','t','e',' ','D','3','7','0',' ',' ',' ',' ',' ',' ',' ',' ',' ',0,0};
struct tft_widget w_strD370={
	.status = 0x01,
	.window = &Screen_gwin,
	.text_block = NULL,
	.code_block = MENU_strD370,
	.data = NULL,
	.func = widget_txt_simple,
};

#define MENU_R220 5
const static uint8_t MENU_strR220[]={fSET_cursorXY(0,6),' ',Т,а,р,'i',л,к,а,' ','R','2','2','0','|','R','1','4','4',' ',' ',0,0};// Plate D200
const static uint8_t MENU_strR220_english[]={fSET_cursorXY(0,6),' ','P','l','a','t','e',' ','R','2','2','0','|','R','1','4','4',' ',' ',' ',' ',0,0};
struct tft_widget w_strR220={
	.status = 0x01,
	.window = &Screen_gwin,
	.text_block = NULL,
	.code_block = MENU_strR220,
	.data = NULL,
	.func = widget_txt_simple,
};
#define MENU_L200x140 6
const static uint8_t MENU_str200X140[]={fSET_cursorXY(0,7),' ',Т,а,р,'i',л,к,а,' ','2','0','0','x','1','4','0',' ',' ',' ',' ',0,0};// 200x140
const static uint8_t MENU_str200X140_english[]={fSET_cursorXY(0,7),' ','P','l','a','t','e',' ','2','0','0','x','1','4','0',' ',' ',' ',' ',' ',' ',0,0};
struct tft_widget w_str200x140={
	.status = 0x01,
	.window = &Screen_gwin,
	.text_block = NULL,
	.code_block = MENU_str200X140,
	.data = NULL,
	.func = widget_txt_simple,
};

#define MENU_MANUAL 7
const static uint8_t MENU_manual[]={fSET_cursorXY(0,8),' ',Н,а,л,а,ш,т,о,в,а,н,и,й,' ',' ',' ',' ',' ',' ',' ',0,0};// Custom
const static uint8_t MENU_manual_english[]={fSET_cursorXY(0,8),' ','C','u','s','t','o','m',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',0,0};
struct tft_widget w_strManual={
	.status = 0x01,
	.window = &Screen_gwin,
	.text_block = NULL,
	.code_block = MENU_manual,
	.data = NULL,
	.func = widget_txt_simple,
};


/* Settings part of the menu (rows 12..): OK opens a settings screen; leaving the menu only through
 * "Зберегти та вийти" or "Вийти", so a stray OK does not close it. */
#define MENU_SETTINGS_MANUAL 8
const static uint8_t MENU_settings_manual[]={fSET_cursorXY(0,12),' ',Н,а,л,а,ш,т,о,в,а,н,и,й,' ',р,е,ж,и,м,0,0};// Custom mode settings
const static uint8_t MENU_settings_manual_english[]={fSET_cursorXY(0,12),' ','C','u','s','t','o','m',' ','m','o','d','e',' ',' ',' ',' ',' ',' ',' ',' ',0,0};
struct tft_widget w_settings_manual={
	.status = 0x01,
	.window = &Screen_gwin,
	.text_block = NULL,
	.code_block = MENU_settings_manual,
	.data = NULL,
	.func = widget_txt_simple,
};

#define MENU_SETTINGS_THERMOCOUPLE 9
const static uint8_t MENU_settings_thermocouple[]={fSET_cursorXY(0,13),' ',К,о,р,е,к,ц,'i',я,' ',т,е,р,м,о,п,а,р,' ',0,0};// Thermocouple correction (to do)
const static uint8_t MENU_settings_thermocouple_english[]={fSET_cursorXY(0,13),' ','T','h','e','r','m','o','c','o','u','p','l','e',' ','c','o','r','r','.',' ',0,0};
struct tft_widget w_settings_thermocouple={
	.status = 0x01,
	.window = &Screen_gwin,
	.text_block = NULL,
	.code_block = MENU_settings_thermocouple,
	.data = NULL,
	.func = widget_txt_simple,
};

#define MENU_SETTINGS_CAN 10
const static uint8_t MENU_settings_can[]={fSET_cursorXY(0,14),' ','C','A','N',' ',п,а,н,е,л,'i',' ',' ',' ',' ',' ',' ',' ',' ',' ',0,0};// CAN of the panel (to do)
const static uint8_t MENU_settings_can_english[]={fSET_cursorXY(0,14),' ','C','A','N',' ','o','f',' ','t','h','e',' ','p','a','n','e','l',' ',' ',' ',0,0};
struct tft_widget w_settings_can={
	.status = 0x01,
	.window = &Screen_gwin,
	.text_block = NULL,
	.code_block = MENU_settings_can,
	.data = NULL,
	.func = widget_txt_simple,
};

#define MENU_SETTINGS_CAN_OUTPUTS 11
const static uint8_t MENU_settings_can_outputs[]={fSET_cursorXY(0,15),' ','C','A','N',' ',в,и,х,о,д,и,' ',' ',' ',' ',' ',' ',' ',' ',' ',0,0};// CAN outputs of the PLC commanded by the panel
const static uint8_t MENU_settings_can_outputs_english[]={fSET_cursorXY(0,15),' ','C','A','N',' ','o','u','t','p','u','t','s',' ',' ',' ',' ',' ',' ',' ',' ',0,0};
struct tft_widget w_settings_can_outputs={
	.status = 0x01,
	.window = &Screen_gwin,
	.text_block = NULL,
	.code_block = MENU_settings_can_outputs,
	.data = NULL,
	.func = widget_txt_simple,
};

#define MENU_SETTINGS_SDO 12
const static uint8_t MENU_settings_sdo[]={fSET_cursorXY(0,16),' ','S','D','O',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',0,0};// SDO: answer while the machine works
struct tft_widget w_settings_sdo={
	.status = 0x01,
	.window = &Screen_gwin,
	.text_block = NULL,
	.code_block = MENU_settings_sdo,
	.data = NULL,
	.func = widget_txt_simple,
};

#define MENU_LANGUAGE 13
// the same text in both languages, so it can be found by anyone; the end shows the language chosen
const static uint8_t MENU_language[]={fSET_cursorXY(0,17),' ',М,о,в,а,' ','/',' ','L','a','n','g','u','a','g','e',' ',' ','U','A',0,0};
const static uint8_t MENU_language_english[]={fSET_cursorXY(0,17),' ',М,о,в,а,' ','/',' ','L','a','n','g','u','a','g','e',' ',' ','E','N',0,0};
struct tft_widget w_language={
	.status = 0x01,
	.window = &Screen_gwin,
	.text_block = NULL,
	.code_block = MENU_language,
	.data = NULL,
	.func = widget_txt_simple,
};

#define MENU_SAVE_EXIT 14
const static uint8_t MENU_save_exit[]={fSET_cursorXY(0,18),' ',З,б,е,р,е,г,т,и,' ',т,а,' ',в,и,й,т,и,' ',' ',0,0};//Save and exit
const static uint8_t MENU_save_exit_english[]={fSET_cursorXY(0,18),' ','S','a','v','e',' ','a','n','d',' ','e','x','i','t',' ',' ',' ',' ',' ',' ',0,0};
struct tft_widget w_save_exit={
	.status = 0x01,
	.window = &Screen_gwin,
	.text_block = NULL,
	.code_block = MENU_save_exit,
	.data = NULL,
	.func = widget_txt_simple,
};
#define MENU_EXIT 15
const static uint8_t MENU_exit[]={fSET_cursorXY(0,19),' ',В,и,й,т,и,' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',0,0};//Exit
const static uint8_t MENU_exit_english[]={fSET_cursorXY(0,19),' ','E','x','i','t',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',0,0};
struct tft_widget w_exit={
	.status = 0x01,
	.window = &Screen_gwin,
	.text_block = NULL,
	.code_block = MENU_exit,
	.data = NULL,
	.func = widget_txt_simple,
};

static struct tft_widget* const Screen_gwidgets[]={

		&w_gmenu,
		&w_strD200,
		&w_strD275,
		&w_strD300,
		&w_strD370,
		&w_strR220,
		&w_str200x140,
		&w_strManual,
		&w_settings_manual,       // MENU_SETTINGS_MANUAL
		&w_settings_thermocouple, // MENU_SETTINGS_THERMOCOUPLE
		&w_settings_can,          // MENU_SETTINGS_CAN
		&w_settings_can_outputs,  // MENU_SETTINGS_CAN_OUTPUTS
		&w_settings_sdo,          // MENU_SETTINGS_SDO
		&w_language,              // MENU_LANGUAGE
		&w_save_exit,             // MENU_SAVE_EXIT
		&w_exit,                  // MENU_EXIT

};

uint8_t screen_gbuild[]={0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15};
uint8_t screen_gdynamic[]={0};
void Screen_gkeys(struct TFT_panel* tft);
const struct tft_screen
Screen_gm={

	    .widgets = Screen_gwidgets,
		.n_widgets = sizeof(Screen_gwidgets)/sizeof(Screen_gwidgets[0]),
	    .build_widgets = screen_gbuild,			 // number
	    .n_build_widgets = sizeof(screen_gbuild),
	    .dynamic_widgets = screen_gdynamic, 		 // number widgets
	    .n_dynamic_widgets =sizeof(screen_gdynamic),
		.func_keys = Screen_gkeys,
	    .next = &Screen1,
	    .prev = NULL,

};




////////////////////////////////// SCREEN LOG: terminal of received CAN frames //////////////////////////////////
/* Screen: title (line 0) and hint (line 19) in console18pt, between them a scroll area in console8pt
 * (8x11, 40 columns, 39 lines; the fixed bottom strip is 27 frame lines including the hint). The title and the hint are one static widget, at its end fCALL_Widget_block
 * turns scrolling on; then the dynamic widget prints the frames, always to the bottom line of the area. */

struct tft_window View_can_full_win={           // whole screen: the page
	.image_x0 = 0,   .image_y0 = 0,
	.image_x1 = 0x13F, .image_y1 = 0x1dF,
	.cursor_x = 0,   .cursor_y = 0,
	.color_font = color_WHITE, .color_background = color_BLACK,
	.font = console18pt,
};

struct tft_window View_can_win={                // scroll area (y 24..455): font 8x11, 40 columns, 39 text lines
	.image_x0 = 0,   .image_y0 = 24,
	.image_x1 = 0x13F, .image_y1 = 24 + 18*24 - 1,
	.cursor_x = 0,   .cursor_y = 0,
	.color_font = color_WHITE, .color_background = color_BLACK,
	.font = console8pt,
};

#define VIEW_CAN_SCROLL_ON_WIDGET   1
#define VIEW_CAN_LINE_WIDGET        2
#define VIEW_CAN_SCROLL_OFF_WIDGET  3
#define VIEW_CAN_COUNT_WIDGET       4

// 0: page = title + hint + scrolling on (calls widget 1)
const static uint8_t
screen_view_can_page[]={
		fSET_cursorXY(0,0),fSAVE_background,fSET_background(0x01,0x28),
		' ','C','A','N',' ','R','X',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',
		fLOAD_background,
		fSET_cursorXY(0,19),fSAVE_background,fSET_background(0x01,0x28),
		' ','O','K',' ',' ',В,и,й,т,и,' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',
		fLOAD_background,
		fCALL_Widget_block(VIEW_CAN_SCROLL_ON_WIDGET),
		0,0};
const static uint8_t
screen_view_can_page_english[]={
		fSET_cursorXY(0,0),fSAVE_background,fSET_background(0x01,0x28),
		' ','C','A','N',' ','R','X',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',
		fLOAD_background,
		fSET_cursorXY(0,19),fSAVE_background,fSET_background(0x01,0x28),
		' ','O','K',' ',' ','E','x','i','t',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',
		fLOAD_background,
		fCALL_Widget_block(VIEW_CAN_SCROLL_ON_WIDGET),
		0,0};
const static
uint8_t MENU_general_english[]={
		fSET_font18pt,fSAVE_background,fSET_background(0x04,0x00),
		fSET_cursorXY(0,0) ,' ','M','a','c','h','i','n','e',' ','p','r','o','g','r','a','m',' ',' ',' ',' ',
		fSET_cursorXY(0,10),' ','S','e','t','t','i','n','g','s',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',
		fLOAD_background,
		0,0,0
};
const static uint8_t
screen1_menu_code_english[]={
		fSET_cursorXY(0,19),fSAVE_background,fSET_background(0x01,0x28),
		0x20,'O','K',0x20,'M','e','n','u',0x20,0x20,0x98,'T','e','r','m',0x20,0x97,'c','a','n',fLOAD_background,
		0,0,0
};

const static uint8_t screen_view_can_scroll_on[] ={fSCROLL_ON,0,0};    // window View_can_win
const static uint8_t screen_view_can_scroll_off[]={fSCROLL_OFF,0,0};

// line buffer: the beginning "[scroll without clearing] ID: on a colored background" is ready, the rest (ID digits, "D:", DLC, data, spaces) is written by widget_print_view_can
uint8_t screen_view_can_line[VIEW_CAN_LINE_SIZE]={fSCROLL_NEXT,fSAVE_background,
		fSET_background(VIEW_CAN_COLOR_ID_HI,VIEW_CAN_COLOR_ID_LO),'I','D',':',fLOAD_background,0};

struct tft_widget w_view_can_page={ .status = 0x01, .window = &View_can_full_win, .text_block = NULL,
		.code_block = screen_view_can_page, .data = NULL, .func = NULL };
struct tft_widget w_view_can_scroll_on ={ .status = 0x00, .window = &View_can_win, .text_block = NULL,
		.code_block = screen_view_can_scroll_on,  .data = NULL, .func = NULL };
struct tft_widget w_view_can_scroll_off={ .status = 0x00, .window = &View_can_win, .text_block = NULL,
		.code_block = screen_view_can_scroll_off, .data = NULL, .func = NULL };

struct w_view_can_frame view_can_frame={
	.text = screen_view_can_line,
	.panel = &TFT_CAN_module,
	.num_widget = VIEW_CAN_LINE_WIDGET,
};

struct tft_widget w_view_can_line={             // dynamic: status = 1 -> print the frame from view_can_frame
	.status = 0,
	.window = &View_can_win,
	.text_block = NULL,
	.code_block = screen_view_can_line,
	.data = &view_can_frame,
	.func = widget_print_view_can,
};

uint32_t view_can_rx_count, view_can_lost_base, view_can_shown_n, view_can_shown_l, view_can_last_ms;

// received frame -> log widget (printed at the next dynamic_build_widgets)
void view_can_put(const struct CAN_frame* f){

	view_can_frame.id  = f->id;
	view_can_frame.ext = f->ext;
	view_can_frame.dlc = f->dlc > 8 ? 8 : f->dlc;
	for(uint8_t i = 0; i < 8; i++) view_can_frame.data[i] = ((const uint8_t*)f->msg)[i];
	w_view_can_line.status = 1;
	view_can_rx_count++;
}

/*--- Counters in the title: N - frames received since entering the screen, L - lost (receive queue overflow, 999 = 999 or more) ---*/
extern uint32_t panel_rx_lost(void);   // src/main.c: how many frames did not fit into the receive queue
extern uint8_t  panel_rx_idle(void);   // src/main.c: 1 - the receive queue is empty
extern uint32_t panel_ms(void);        // src/main.c: time, ms

// the digits N:00000 and L000 change in place; positions: 10 (FUNC,SET_cursorXY,x,y + FUNC,SAVE_background + FUNC,SET_background,a,b), N=10..11, digits 12..16, L=18, digits 19..21
#define VIEW_CAN_COUNT_N_POS 12
#define VIEW_CAN_COUNT_L_POS 19
uint8_t screen_view_can_count[]={
		fSET_cursorXY(8,0),fSAVE_background,fSET_background(0x01,0x28),
		'N',':','0','0','0','0','0',' ','L','0','0','0',
		fLOAD_background,0,0};

static void view_can_digits(uint8_t* p, uint32_t v, uint8_t n){ while(n){ n--; p[n] = '0' + v % 10; v /= 10; } }

void widget_print_view_can_count(void* str){
	uint32_t lost = panel_rx_lost() - view_can_lost_base;
	if(lost > 999) lost = 999;
	view_can_digits(screen_view_can_count + VIEW_CAN_COUNT_N_POS, view_can_rx_count % 100000, 5);
	view_can_digits(screen_view_can_count + VIEW_CAN_COUNT_L_POS, lost, 3);
	view_can_shown_n = view_can_rx_count;
	view_can_shown_l = lost;
	tft_print_widget(&TFT_CAN_module, VIEW_CAN_COUNT_WIDGET);
}

struct tft_widget w_view_can_count={            // dynamic: status = 1 -> redraw the counters
	.status = 0,
	.window = &View_can_full_win,
	.text_block = NULL,
	.code_block = screen_view_can_count,
	.data = &view_can_rx_count,
	.func = widget_print_view_can_count,
};

// viewer mode: the frame is printed immediately (without the dynamic widget queue), the main loop does nothing else
void view_can_show(const struct CAN_frame* f){
	view_can_put(f);
	w_view_can_line.status = 0;
	widget_print_view_can(&view_can_frame);
}

// enter the screen: reset the counters (losses are counted from the current value)
void view_can_enter(void){
	view_can_rx_count = 0;
	view_can_lost_base = panel_rx_lost();
	view_can_shown_n = 0xFFFFFFFF;               // force a redraw
	view_can_last_ms = panel_ms();
	w_view_can_count.status = 1;
}

// call on every pass of the main loop: the counters are drawn only when the receive queue is empty, at most 10 times per second
void view_can_tick(void){
	if(!panel_rx_idle()) return;
	uint32_t now = panel_ms();
	if(now - view_can_last_ms < 100) return;
	uint32_t lost = panel_rx_lost() - view_can_lost_base;
	if(lost > 999) lost = 999;
	if(view_can_rx_count == view_can_shown_n && lost == view_can_shown_l) return;
	view_can_last_ms = now;
	w_view_can_count.status = 1;
}

// no frames: update the N/L counters (drawn immediately, in viewer mode the main loop does not call dynamic_build_widgets)
void view_can_idle(void){
	view_can_tick();
	if(w_view_can_count.status){
		w_view_can_count.func(w_view_can_count.data);
		w_view_can_count.status = 0;
	}
}

static struct tft_widget* const Screen_view_can_widgets[]={
		&w_view_can_page,         // 0
		&w_view_can_scroll_on,    // 1  VIEW_CAN_SCROLL_ON_WIDGET
		&w_view_can_line,         // 2  VIEW_CAN_LINE_WIDGET
		&w_view_can_scroll_off,   // 3  VIEW_CAN_SCROLL_OFF_WIDGET
		&w_view_can_count,        // 4  VIEW_CAN_COUNT_WIDGET
};

uint8_t screen_view_can_build[]={0};            // one page, scrolling is switched on inside it
uint8_t screen_view_can_dynamic[]={VIEW_CAN_LINE_WIDGET,VIEW_CAN_COUNT_WIDGET};
void Screen_view_can_keys(struct TFT_panel* tft);

const struct tft_screen
Screen_view_can={
	    .widgets = Screen_view_can_widgets,
		.n_widgets = sizeof(Screen_view_can_widgets)/sizeof(Screen_view_can_widgets[0]),
	    .build_widgets = screen_view_can_build,
	    .n_build_widgets = sizeof(screen_view_can_build),
	    .dynamic_widgets = screen_view_can_dynamic,
	    .n_dynamic_widgets = sizeof(screen_view_can_dynamic),
		.func_keys = Screen_view_can_keys,
	    .next = &Screen1,
	    .prev = NULL,
};


////////////////////////////////// SCREEN TERMINAL: printk messages //////////////////////////////////
/* The same page layout as the CAN frame viewer (title, hint, scroll area View_can_win in console8pt);
 * the text is drawn character by character by terminal_screen_service() in panel.c. */

#define TERMINAL_SCROLL_ON_WIDGET   1
#define TERMINAL_SCROLL_OFF_WIDGET  2

// 0: page = title + hint + scrolling on (calls widget 1)
const static uint8_t
screen_terminal_page[]={
		fSET_cursorXY(0,0),fSAVE_background,fSET_background(0x01,0x28),
		' ',Т,е,р,м,'i',н,а,л,' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',
		fLOAD_background,
		fSET_cursorXY(0,19),fSAVE_background,fSET_background(0x01,0x28),
		' ','O','K',' ',' ',В,и,й,т,и,' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',
		fLOAD_background,
		fCALL_Widget_block(TERMINAL_SCROLL_ON_WIDGET),
		0,0};
const static uint8_t
screen_terminal_page_english[]={
		fSET_cursorXY(0,0),fSAVE_background,fSET_background(0x01,0x28),
		' ','T','e','r','m','i','n','a','l',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',
		fLOAD_background,
		fSET_cursorXY(0,19),fSAVE_background,fSET_background(0x01,0x28),
		' ','O','K',' ',' ','E','x','i','t',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',
		fLOAD_background,
		fCALL_Widget_block(TERMINAL_SCROLL_ON_WIDGET),
		0,0};

struct tft_widget w_terminal_page={ .status = 0x01, .window = &View_can_full_win, .text_block = NULL,
		.code_block = screen_terminal_page, .data = NULL, .func = NULL };

static struct tft_widget* const Screen_terminal_widgets[]={
		&w_terminal_page,         // 0
		&w_view_can_scroll_on,    // 1  TERMINAL_SCROLL_ON_WIDGET  (window View_can_win)
		&w_view_can_scroll_off,   // 2  TERMINAL_SCROLL_OFF_WIDGET
};

uint8_t screen_terminal_build[]={0};            // one page, scrolling is switched on inside it
void Screen_terminal_keys(struct TFT_panel* tft);

const struct tft_screen
Screen_terminal={
	    .widgets = Screen_terminal_widgets,
		.n_widgets = sizeof(Screen_terminal_widgets)/sizeof(Screen_terminal_widgets[0]),
	    .build_widgets = screen_terminal_build,
	    .n_build_widgets = sizeof(screen_terminal_build),
	    .dynamic_widgets = NULL,
	    .n_dynamic_widgets = 0,
		.func_keys = Screen_terminal_keys,
	    .next = &Screen1,
	    .prev = NULL,
};



////////////////////////////////// SETTINGS SCREENS: custom mode, thermocouple correction, CAN //////////////////////////////////
/* Only the title (row 0) is a static widget; the field rows, "Назад" and the hint (row 19) are drawn by the settings
 * engine in panel.c (settings_screen_*), because their colours change with the cursor and the edit mode. */

#define SETTINGS_SCREEN_BACKGROUND 0x0003    // the same as the program menu (Screen_gwin)

struct tft_window Screen_settings_win={
	.image_x0 = 0,   .image_y0 = 0,
	.image_x1 = 0x13F, .image_y1 = 0x1dF,
	.cursor_x = 0,   .cursor_y = 0,
	.color_font = color_WHITE, .color_background = SETTINGS_SCREEN_BACKGROUND,
	.font = console18pt,
};

void Screen_settings_keys(struct TFT_panel* tft);
uint8_t screen_settings_build[]={0};

#define SETTINGS_TITLE(...) {fSET_cursorXY(0,0),fSAVE_background,fSET_background(0x04,0x00),__VA_ARGS__,fLOAD_background,0,0}
#define SETTINGS_SCREEN(name, page_widget, widget_list) \
const struct tft_screen name={ \
	    .widgets = widget_list, \
		.n_widgets = 1, \
	    .build_widgets = screen_settings_build, \
	    .n_build_widgets = sizeof(screen_settings_build), \
	    .dynamic_widgets = NULL, \
	    .n_dynamic_widgets = 0, \
		.func_keys = Screen_settings_keys, \
	    .next = &Screen_gm, \
	    .prev = NULL, \
}

// 1. custom mode
const static uint8_t screen_manual_page[]=SETTINGS_TITLE(' ',Н,а,л,а,ш,т,о,в,а,н,и,й,' ',р,е,ж,и,м,' ');
const static uint8_t screen_manual_page_english[]=SETTINGS_TITLE(' ','C','u','s','t','o','m',' ','m','o','d','e',' ',' ',' ',' ',' ',' ',' ',' ');
struct tft_widget w_manual_page={ .status = 0x01, .window = &Screen_settings_win, .text_block = NULL,
		.code_block = screen_manual_page, .data = NULL, .func = NULL };
static struct tft_widget* const Screen_manual_widgets[]={ &w_manual_page };
SETTINGS_SCREEN(Screen_manual, w_manual_page, Screen_manual_widgets);

// 2. thermocouple correction
const static uint8_t screen_correction_page[]=SETTINGS_TITLE(' ',К,о,р,е,к,ц,'i',я,' ',т,е,р,м,о,п,а,р,' ',' ');
const static uint8_t screen_correction_page_english[]=SETTINGS_TITLE(' ','T','h','e','r','m','o','c','o','u','p','l','e',' ','c','o','r','r','.',' ');
struct tft_widget w_correction_page={ .status = 0x01, .window = &Screen_settings_win, .text_block = NULL,
		.code_block = screen_correction_page, .data = NULL, .func = NULL };
static struct tft_widget* const Screen_correction_widgets[]={ &w_correction_page };
SETTINGS_SCREEN(Screen_correction, w_correction_page, Screen_correction_widgets);

// 3. CAN of the panel
const static uint8_t screen_can_settings_page[]=SETTINGS_TITLE(' ','C','A','N',' ',п,а,н,е,л,'i',' ',' ',' ',' ',' ',' ',' ',' ',' ');
const static uint8_t screen_can_settings_page_english[]=SETTINGS_TITLE(' ','C','A','N',' ','o','f',' ','t','h','e',' ','p','a','n','e','l',' ',' ',' ');
struct tft_widget w_can_settings_page={ .status = 0x01, .window = &Screen_settings_win, .text_block = NULL,
		.code_block = screen_can_settings_page, .data = NULL, .func = NULL };
static struct tft_widget* const Screen_can_settings_widgets[]={ &w_can_settings_page };
SETTINGS_SCREEN(Screen_can_settings, w_can_settings_page, Screen_can_settings_widgets);

// 4. CAN outputs: where the panel sends the commands for the heaters and the cylinder relay
const static uint8_t screen_can_outputs_page[]=SETTINGS_TITLE(' ','C','A','N',' ',в,и,х,о,д,и,' ',' ',' ',' ',' ',' ',' ',' ',' ');
const static uint8_t screen_can_outputs_page_english[]=SETTINGS_TITLE(' ','C','A','N',' ','o','u','t','p','u','t','s',' ',' ',' ',' ',' ',' ',' ',' ');
struct tft_widget w_can_outputs_page={ .status = 0x01, .window = &Screen_settings_win, .text_block = NULL,
		.code_block = screen_can_outputs_page, .data = NULL, .func = NULL };
static struct tft_widget* const Screen_can_outputs_widgets[]={ &w_can_outputs_page };
SETTINGS_SCREEN(Screen_can_outputs, w_can_outputs_page, Screen_can_outputs_widgets);

// 5. SDO: how the panel answers SDO requests while the machine works (in the setup mode always)
const static uint8_t screen_sdo_page[]=SETTINGS_TITLE(' ','S','D','O',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ');
struct tft_widget w_sdo_page={ .status = 0x01, .window = &Screen_settings_win, .text_block = NULL,
		.code_block = screen_sdo_page, .data = NULL, .func = NULL };
static struct tft_widget* const Screen_sdo_widgets[]={ &w_sdo_page };
SETTINGS_SCREEN(Screen_sdo, w_sdo_page, Screen_sdo_widgets);



/*-------------------------------- Widget configure MATRIX -------------------------------------*/

struct tft_window Screen_Config_Matrix={

	.image_x0 = 0,
	.image_y0 = 0,
	.image_x1 = 0x13F,
	.image_y1 = 0x1dF,
	.cursor_x = 0,
	.cursor_y = 0,
	.color_font = color_WHITE,
	.color_background = 0x0003,
	.font = console18pt,

};

/*-------------------------------- Widget configure PUNCH -------------------------------------*/

struct tft_window Screen_Config_Punch={

	.image_x0 = 0,
	.image_y0 = 0,
	.image_x1 = 0x13F,
	.image_y1 = 0x1dF,
	.cursor_x = 0,
	.cursor_y = 0,
	.color_font = color_WHITE,
	.color_background = 0x0003,
	.font = console18pt,

};

/*-------------------------------- Widget configure Rele delay -------------------------------------*/

struct tft_window Screen_Config_Rdelay={

	.image_x0 = 0,
	.image_y0 = 0,
	.image_x1 = 0x13F,
	.image_y1 = 0x1dF,
	.cursor_x = 0,
	.cursor_y = 0,
	.color_font = color_WHITE,
	.color_background = 0x0003,
	.font = console18pt,

};

/*-------------------------------- Widget configure Counter -------------------------------------*/

struct tft_window Screen_Config_Counter={

	.image_x0 = 0,
	.image_y0 = 0,
	.image_x1 = 0x13F,
	.image_y1 = 0x1dF,
	.cursor_x = 0,
	.cursor_y = 0,
	.color_font = color_WHITE,
	.color_background = 0x0003,
	.font = console18pt,

};
/*-------------------------------- Widget configure Pnevmo -------------------------------------*/

struct tft_window Screen_Config_Pnevmo={

	.image_x0 = 0,
	.image_y0 = 0,
	.image_x1 = 0x13F,
	.image_y1 = 0x1dF,
	.cursor_x = 0,
	.cursor_y = 0,
	.color_font = color_WHITE,
	.color_background = 0x0003,
	.font = console18pt,

};

/*-------------------------------- Widget configure 230V -------------------------------------*/

struct tft_window Screen_Config_230V={

	.image_x0 = 0,
	.image_y0 = 0,
	.image_x1 = 0x13F,
	.image_y1 = 0x1dF,
	.cursor_x = 0,
	.cursor_y = 0,
	.color_font = color_WHITE,
	.color_background = 0x0003,
	.font = console18pt,

};

#endif /* INC_TFT_WIDGETS_H_ */
