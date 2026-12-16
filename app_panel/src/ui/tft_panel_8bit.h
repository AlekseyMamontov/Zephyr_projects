/*
 * tft_panel.h
 *
 *  Created on: Dec 10, 2023
 *      Author: oleksii
 *
 rgb888 to rgb565
 (uint8_t r, uint8_t g, uint8_t b) {
 return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
 }
#include "fonts.h"
 *
 *
 *
 *
 */


#ifndef INC_TFT_PANEL_8BIT_H_
#define INC_TFT_PANEL_8BIT_H_

// Pixel output functions can be kept in RAM (no flash wait states): Zephyr, CONFIG_TFT_RAMFUNC=y (file ramfunc.conf).
// Without this option (and outside Zephyr) the macro is empty and the code stays in flash.
#if defined(CONFIG_TFT_RAMFUNC)
#include <zephyr/linker/sections.h>
#define TFT_RAMFUNC __ramfunc
#else
#define TFT_RAMFUNC
#endif

#include <stdio.h>
#include "tft_init_display.h"
#include "fonts.h"




#define pinRD 3
#define pinWR 4
#define pinRS 5
#define pinCS 6
#define pinRST 7


#define tft_RD   0x01 << pinRD
#define tft_WR   0x01 << pinWR
#define tft_RS   0x01 << pinRS
#define tft_CS   0x01 << pinCS
#define tft_RST  0x01 << pinRST
#define tft_data 0b11111111 //a0-a7
#define tft_pause //HAL_Delay(1)

#define pin_key_up 2
#define pin_key_down 0
#define pin_key_ok 1


#define MAX_KEYS 3
#define tft_key_up   0x01 << pin_key_up
#define tft_key_down 0x01 << pin_key_down
#define tft_key_ok	 0x01 << pin_key_ok


#define color_BLACK		0x0000
#define color_WHITE		0xFFFF
#define color_RED		0xF800
#define color_GREEN		0x0400
#define color_BLUE		0x001F
#define color_SILVER	0xC618
#define color_GRAY		0x8410
#define color_MAROON	0x8000
#define color_YELLOW	0xFFE0
#define color_OLIVE		0x8400
#define color_LIME		0x07E0
#define color_AQUA		0x07FF
#define color_TEAL		0x0410
#define color_NAVY		0x0010
#define color_FUCHSIA	0xF81F
#define color_PURPLE	0x8010

#define TEMP_MAX    999       // maximum displayed temperature (a 3-digit field)
#define TEMP_FAULT  0xFFFF    // thermocouple break (the PLC sends 0xFFFF; any value above TEMP_MAX is taken as this)
#define TEMP_NO_DATA 0xFFFE   // no temperature frame from the module for TEMPERATURE_TIMEOUT_MS (set by the panel)

// number32pt: blank, digits '0'..'9', icons 0x3A..0x3F (230V, button off/on, pim, pin, ERROR),
// then these glyphs (only with that font)
#define NUMBER32_DASH      0x40   // '-'
#define NUMBER32_LETTER_C  0x41   // 'C'
#define NUMBER32_LETTER_A  0x42   // 'A'
#define NUMBER32_LETTER_N  0x43   // 'n'


volatile uint16_t tft_pause_ms = 0;
 struct TFT_panel;
// --------------- Struct tft_display -----------//

struct tft_window {

	uint16_t image_x0;
	uint16_t image_y0;
	uint16_t image_x1;
	uint16_t image_y1;
	uint16_t cursor_x;
	uint16_t cursor_y;
	uint16_t color_font;
	uint16_t color_background;
	uint16_t color_a_background;
	const uint8_t *font;
	uint8_t  scroll;       // 1 - hardware scrolling is on (see tft_scroll_enable)
	uint16_t scroll_vsp;   // offset of the scroll area start inside the window, in frame memory lines

};
// sprite
struct tft_sprite{	//_rgb565
  uint16_t	x;
  uint16_t 	y;
  uint16_t  width;
  uint16_t  height;
 const uint8_t* 	 pixeldata;
};

// static - widgets

struct tft_widget {

	struct tft_window*  window;
	const uint8_t*		code_block;
	uint8_t**			text_block;
	const struct
	tft_sprite**		image_block;
	void *				data;
	void				(*func)(void* data);

	uint8_t			n_texts;
	uint8_t			n_images;
	uint8_t 		status;
};



struct tft_screen{

	// Widgets

    struct tft_widget*
    const*         widgets;      // const array (flash) of pointers to widgets (RAM: status changes)
    uint8_t    	    n_widgets;
    uint8_t*       build_widgets; // number
    uint8_t    	    n_build_widgets;
    uint8_t*       dynamic_widgets; // number widgets
    uint8_t    	    n_dynamic_widgets;

    void (*func_keys)(struct TFT_panel*);

    const struct tft_screen *next;
    const struct tft_screen *prev;

};

/*------------------------- keys buffers ------------------------*/

#define MAX_BUFFER_KEY 20



struct KEY_buffer{

	uint8_t* r_keys;
	uint8_t* w_keys;
	uint8_t* begin_buf;
	uint8_t* end_buf;

};
uint8_t read_keys_buffer(struct KEY_buffer* key){

	uint8_t res = 0;
	if(key == NULL) return res;
	if(key->r_keys == key->w_keys) return res;
	res = *(key->r_keys);
	(key->r_keys)++;
	if(key->r_keys >= key->end_buf) key->r_keys = key->begin_buf;
	return res;

};
uint8_t write_keys_buffer(struct KEY_buffer* key,uint8_t data){

	if(key == NULL || !data) return 1;
	uint8_t* wr = key->w_keys;
	*(key->w_keys) = data;
	  key->w_keys++;
	if(key->w_keys >= key->end_buf) key->w_keys = key->begin_buf;
	if(key->r_keys == key->w_keys){ key->w_keys = wr; return 1;};

	return 0;
};

void Keyboard_init(struct KEY_buffer*,uint8_t* ,uint8_t size);

/*---------------------------------------------------------------*/

struct TFT_panel {

	// Init
	const uint8_t* init_tft;
	// Window
	struct tft_window* window;
	// Screen
	const struct tft_screen* screens;
	// CAN
	struct CAN_buffer* msg_can_buffer;
	// Keys
	struct KEY_buffer* keys_buffer;


};


struct tft_stm32raw{

	uint32_t color_pixel;
	uint32_t background_pixel;
	uint32_t alfa_pixel;
	uint32_t border_pixel;

};


/**************** TFT module ***************/

#define TFT_BUS (*((volatile uint8_t*)&(GPIOA->ODR)))

void tft_command(uint8_t command){

	TFT_BUS = command;
	GPIOB->BRR = tft_RS|tft_WR;
	tft_pause;
	GPIOB->BSRR = tft_RS|tft_WR;
	tft_pause;
};
void tft_data8 (uint8_t data){

	TFT_BUS = data;
	GPIOB->BRR =  tft_WR;
	tft_pause;
	GPIOB->BSRR = tft_WR;
	tft_pause;
};
void tft_data16 (uint16_t data){

	TFT_BUS = data >> 8;
	GPIOB->BRR =  tft_WR; // \_
	GPIOB->BSRR = tft_WR; // _/
	TFT_BUS = data & 0xFF;
	GPIOB->BRR =  tft_WR;
	GPIOB->BSRR = tft_WR;

};
const uint8_t* tft_data8_block (const uint8_t* block, uint32_t size){

	for(uint32_t i=0; i< size; i++){

		TFT_BUS = *block++;
		GPIOB->BRR =  tft_WR;
		tft_pause;
		GPIOB->BSRR = tft_WR;
		tft_pause;
	};
	return block;
};
void tft_data16_block (uint16_t* block, uint32_t size){

	uint16_t data;

	for(uint32_t i=0; i< size; i++){

		data = *(block + i);
		TFT_BUS = data >> 8;
		GPIOB->BRR =  tft_WR;
		tft_pause;
		GPIOB->BSRR = tft_WR;
		tft_pause;
		TFT_BUS = data & 0xFF;
		GPIOB->BRR =  tft_WR;
		tft_pause;
		GPIOB->BSRR = tft_WR;
		tft_pause;

	};

};

TFT_RAMFUNC void tft_fast_fill_window(uint16_t color, uint32_t size){

	uint8_t data_MSB = color >> 8;
	uint8_t data_LSB = color & 0xFF;

	if(data_MSB == data_LSB){          // high and low byte are equal (black 0x0000, white 0xFFFF and 254 more colors):
									   // the data bus is set once, 4 writes per pixel instead of 6
		TFT_BUS = data_MSB;

		for(uint32_t i=0; i< size; i++){

				GPIOB->BRR =  tft_WR;
				GPIOB->BSRR = tft_WR;
				GPIOB->BRR =  tft_WR;
				GPIOB->BSRR = tft_WR;

		};

	}else{

		for(uint32_t i=0; i< size; i++){

				TFT_BUS = data_MSB;
				GPIOB->BRR =  tft_WR;
				GPIOB->BSRR = tft_WR;
				TFT_BUS = data_LSB;
				GPIOB->BRR =  tft_WR;
				GPIOB->BSRR = tft_WR;

		};
	};
};



void tft_set_window(struct tft_window* win){

	tft_command(0x2A);
	tft_data16(win->image_x0);
	tft_data16(win->image_x1);
	tft_command(0x2B);
	tft_data16(win->image_y0);
	tft_data16(win->image_y1);
	tft_command(0x2C);

}

void tft_fast_clear(struct tft_window* win){

	uint16_t nX = win->image_x1 > win->image_x0? win->image_x1 - win->image_x0 :
												 win->image_x0 - win->image_x1 ;
	uint16_t nY = win->image_y1 > win->image_y0? win->image_y1 - win->image_y0 :
												 win->image_y0 - win->image_y1 ;
	uint32_t size = (nX+1)*(nY+1);
	tft_set_window(win);
	tft_fast_fill_window(win->color_background,size);

}

/*------------------------- Hardware scrolling (commands 33h and 37h) ---------------------------
 * The controller (R61581, ILI9488/9486) scrolls vertically the frame memory area
 * [TFA .. TFA+VSA) across the whole display width. The lines above (TFA) and below (BFA) stay fixed.
 * A window with scrolling must span the whole display width, its height must be a whole number of text lines
 * (font[1]); scrolling moves by one text line. Only one scroll area can be on at a time,
 * call tft_scroll_disable() when the screen changes.
 * In scrolling mode MADCTL (36h) bit B5 must be 0 (in your R61581 initialization it is 0). */

#define TFT_LINES 480   // number of frame memory lines vertically

static inline uint16_t tft_scroll_rows(struct tft_window* w){   // text lines in the window
	return (w->image_y1 - w->image_y0 + 1) / w->font[1];
}

// y in window coordinates -> frame memory line number taking the current scroll offset into account
static inline uint16_t tft_scroll_y(struct tft_window* w, uint16_t y){
	uint16_t vsa = tft_scroll_rows(w) * w->font[1];
	return w->image_y0 + ((y - w->image_y0) + w->scroll_vsp) % vsa;
}

// enable scrolling for the window: scroll area = whole text lines of the window, fixed above and below
void tft_scroll_enable(struct tft_window* w){

	uint16_t vsa = tft_scroll_rows(w) * w->font[1];
	uint16_t tfa = w->image_y0;
	uint16_t bfa = TFT_LINES - tfa - vsa;                // TFA + VSA + BFA = 480

	tft_command(0x33);                                   // set_scroll_area
	tft_data16(tfa); tft_data16(vsa); tft_data16(bfa);
	tft_command(0x37);                                   // set_scroll_start: VSP - absolute frame memory line
	tft_data16(tfa);

	w->scroll_vsp = 0;
	w->scroll = 1;
	w->cursor_x = 0;
	w->cursor_y = tft_scroll_rows(w) - 1;               // always write to the bottom line
	tft_fast_clear(w);
}

// return the display to the normal mode (the whole memory is one fixed area)
void tft_scroll_disable(struct tft_window* w){

	tft_command(0x33);
	tft_data16(0); tft_data16(TFT_LINES); tft_data16(0);
	tft_command(0x37);
	tft_data16(0);
	w->scroll = 0;
	w->scroll_vsp = 0;
}

// shift without clearing: the scroll area start moves one line down in memory (circularly), cursor to the start of the bottom line
static inline void tft_scroll_shift(struct tft_window* w){

	uint16_t h    = w->font[1];
	uint16_t rows = tft_scroll_rows(w);
	uint16_t vsa  = rows * h;

	w->scroll_vsp += h;
	if(w->scroll_vsp >= vsa) w->scroll_vsp = 0;
	tft_command(0x37);
	tft_data16(w->image_y0 + w->scroll_vsp);

	w->cursor_x = 0;
	w->cursor_y = rows - 1;                              // a new line is always at the bottom
}

// scroll the window text up by one line and clear the new bottom line with the background; the cursor goes to the last line
void tft_scroll_line(struct tft_window* w){

	uint16_t h    = w->font[1];
	uint16_t y0   = w->image_y0 + w->scroll_vsp;         // top line of the area: it will become the bottom one
	uint16_t x0   = w->image_x0, x1 = w->image_x1;

	// 1. clear the line that will appear at the bottom (physically lines [y0 .. y0+h-1])
	tft_command(0x2A); tft_data16(x0); tft_data16(x1);
	tft_command(0x2B); tft_data16(y0); tft_data16(y0 + h - 1);
	tft_command(0x2C);
	tft_fast_fill_window(w->color_background, (uint32_t)(x1 - x0 + 1) * h);

	// 2. shift
	tft_scroll_shift(w);
}

// the same without clearing: the printed text must fully cover the new bottom line (up to the last cell, spaces too)
void tft_scroll_next(struct tft_window* w){

	tft_scroll_shift(w);
}
;


//------------------- Init tft display ----------------------//

#define STOP_INIT  0xFF
#define PAUSE_INIT 0xFE

void init_tft_display(const uint8_t* buf){

	uint8_t data = 0;
	GPIOB->BSRR = tft_RD|tft_WR|tft_RS|tft_RST;
	GPIOB->BRR  = tft_CS;

	while(*buf != STOP_INIT){

		data = *buf++;
		if(data == PAUSE_INIT){
			k_msleep(*buf++);
			continue;
		}
		tft_command(data);
		data = *buf++;
		if(data == 0) continue;
		buf = tft_data8_block(buf,data);

	};
};




//----------------  Write char to window Screen Panel ---------------//

// Fast variant of tft_write_char: only if the font color and the background color both have equal high and low bytes
// (black 0x0000, white 0xFFFF, 0x1010, 0x0303 and 250 more colors). One bus write and 4 strobes per pixel instead of 6 writes. The condition is checked in tft_put_char (once per character).
TFT_RAMFUNC void tft_write_char_fast (struct tft_window *window,uint8_t symvol){

	uint8_t color = window->color_font >> 8;
	uint8_t background = window->color_background >> 8;

	uint16_t  sizeXfont = *(window->font);
	uint16_t  colXbayt = sizeXfont/8;
	uint16_t  sizeYfont = window->font[1];

	const uint8_t*  mem_znak = window->font + 2;
			  mem_znak +=(symvol*sizeYfont*colXbayt);
	uint8_t   data, mask_data;

	for( uint8_t n=0; n < sizeYfont; n++){

		for (uint8_t l=0; l < colXbayt; l++){

			data = *mem_znak;
			mask_data = 0x80;

			for (uint8_t i=0; i<8 ; i++){

				TFT_BUS = (data & mask_data) ? color : background;
				GPIOB->BRR =  tft_WR;
				GPIOB->BSRR = tft_WR;
				GPIOB->BRR =  tft_WR;
				GPIOB->BSRR = tft_WR;
				mask_data >>= 1;
			};
		mem_znak ++;
		};
	};
};

TFT_RAMFUNC void tft_write_char (struct tft_window *window,uint8_t symvol){

	uint8_t color_msb = window->color_font >> 8;
	uint8_t color_lsb = window->color_font & 0xFF;
	uint8_t background_msb = window->color_background >> 8;
	uint8_t background_lsb = window->color_background & 0xFF;

	uint16_t  sizeXfont = *(window->font);
	uint16_t  colXbayt = sizeXfont/8;
	uint16_t  sizeYfont = window->font[1];

	const uint8_t*  mem_znak = window->font + 2;
			  mem_znak +=(symvol*sizeYfont*colXbayt);
    uint8_t   data, mask_data;


		for( uint8_t n=0; n < sizeYfont; n++){

			for (uint8_t l=0; l < colXbayt; l++){

				data = *mem_znak;
				mask_data = 0x80;

				for (uint8_t i=0; i<8 ; i++){

					if (data & mask_data){

						TFT_BUS = color_msb;
						GPIOB->BRR =  tft_WR;
						GPIOB->BSRR = tft_WR;
						TFT_BUS = color_lsb;
						GPIOB->BRR =  tft_WR;
						GPIOB->BSRR = tft_WR;

					} else {

						TFT_BUS = background_msb;
						GPIOB->BRR =  tft_WR;
						GPIOB->BSRR = tft_WR;
						TFT_BUS = background_lsb;
						GPIOB->BRR =  tft_WR;
						GPIOB->BSRR = tft_WR;

					};
					mask_data >>= 1;
				};
			mem_znak ++;
			};
	  };
};
// Choice of the character output variant: colors with equal bytes - fast, otherwise normal (one comparison per character)
static inline void tft_put_char(struct tft_window *window,uint8_t symvol){
	if(((window->color_font ^ (window->color_font >> 8)) | (window->color_background ^ (window->color_background >> 8))) & 0xFF)
		tft_write_char(window, symvol);
	else
		tft_write_char_fast(window, symvol);
}
//----------------  Write char to window Screen Panel ---------------//

void tft_write_char_alpha (struct tft_window *window,uint8_t symvol,uint8_t asymvol){

	uint8_t color_msb = window->color_font >> 8;
	uint8_t color_lsb = window->color_font & 0xFF;
	uint8_t background_msb = window->color_background >> 8;
	uint8_t background_lsb = window->color_background & 0xFF;
	uint8_t a_background_msb = window->color_a_background >> 8;
	uint8_t a_background_lsb = window->color_a_background & 0xFF;

	uint16_t  sizeXfont = *(window->font);
	uint16_t  colXbayt = sizeXfont/8;
	uint16_t  sizeYfont = window->font[1];

	const uint8_t*  mem_znak = window->font + 2;
	const uint8_t*  mem_aznak = mem_znak;

			  mem_znak +=(symvol*sizeYfont*colXbayt);
			  mem_aznak +=(asymvol*sizeYfont*colXbayt);

    uint8_t   data, mask_data,adata;

		for( uint8_t n=0; n < sizeYfont; n++){

			for (uint8_t l=0; l < colXbayt; l++){

				data = *mem_znak;
				adata = *mem_aznak;
				mask_data = 0x80;

				for (uint8_t i=0; i<8 ; i++){

					if(adata&mask_data){

						if (data & mask_data){
							TFT_BUS = color_msb;
							GPIOB->BRR =  tft_WR;
							GPIOB->BSRR = tft_WR;
							TFT_BUS = color_lsb;
							GPIOB->BRR =  tft_WR;
							GPIOB->BSRR = tft_WR;
						} else {
							TFT_BUS = background_msb;
							GPIOB->BRR =  tft_WR;
							GPIOB->BSRR = tft_WR;
							TFT_BUS = background_lsb;
							GPIOB->BRR =  tft_WR;
							GPIOB->BSRR = tft_WR;
						};
					}else{

						TFT_BUS = a_background_msb;
						GPIOB->BRR =  tft_WR;
						GPIOB->BSRR = tft_WR;
						TFT_BUS = a_background_lsb;
						GPIOB->BRR =  tft_WR;
						GPIOB->BSRR = tft_WR;
					};

					mask_data >>= 1;
				};
			mem_znak ++;
			mem_aznak++;
			};
	  };
};

//---------------------- print char --------------------------//
// printf terminal kursor window

void tft_terminal_print(struct tft_window *window,uint8_t symvol){

uint16_t x0,x1,y0,y1;

	 x0 = (window->font[0])*(window->cursor_x)+(window->image_x0);
	 x1 = x0 + ((window->font[0])-1);

		if(x1 > window->image_x1 ){	x0 = window->image_x0;
									x1 = x0 + ((window->font[0])-1);
									window->cursor_x = 0;
									window->cursor_y = window->cursor_y + 1;
								};

	y0 = (window->font[1])*(window->cursor_y)+(window->image_y0);
	y1 = y0 + ((window->font[1])-1);

		if(y1 > window->image_y1 ){
		if(window->scroll){                     // scrolling: text one line up, write to the last line
			tft_scroll_line(window);
			y0 = (window->font[1])*(window->cursor_y)+(window->image_y0);
			y1 = y0 + ((window->font[1])-1);
		}else{                                  // without scrolling: as before, from the start of the window
			y0 = window->image_y0;
			y1 = y0 + ((window->font[1])-1);
			window->cursor_y = 0;
		};
	};
	if(window->scroll){                         // text line -> frame memory line taking the scroll into account
		y0 = tft_scroll_y(window,y0);
		y1 = y0 + ((window->font[1])-1);
	};
	if(symvol >= 0x20){

		// number32pt holds a blank, '0'..'9', the icons 0x3A..0x3F and the glyphs 0x40..0x43 (NUMBER32_*), the rest is blank
		if(window->font == number32pt){
			symvol = (symvol>0x2F && symvol<0x44)? symvol-0x0f :  0x20 ;
		}

	symvol = symvol - 0x20;

  		tft_command(0x2A);
    	tft_data16(x0);
    	tft_data16(x1);
    	tft_command(0x2B);
    	tft_data16(y0);
    	tft_data16(y1);
    	tft_command(0x2C);

    	if(symvol == 0)                          // space: the cell is filled with the background quickly, without walking over the glyph pixels
    		tft_fast_fill_window(window->color_background, (uint32_t)(window->font[0]) * (window->font[1]));
    	else
    		tft_put_char(window, symvol);

	};

	window->cursor_x = (window->cursor_x) + 1;

};

//------------------


void tft_print_utf8 (struct tft_window *window,uint8_t* buf){

uint16_t x0,x1,y0,y1;
uint8_t symvol = *buf;

	 x0 = (window->font[0])*(window->cursor_x)+(window->image_x0);
	 x1 = x0 + ((window->font[0])-1);

		if(x1 > window->image_x1 ){	x0 = window->image_x0;
									x1 = x0 + ((window->font[0])-1);
									window->cursor_x = 0;
									window->cursor_y = window->cursor_y + 1;
								};

	y0 = (window->font[1])*(window->cursor_y)+(window->image_y0);
	y1 = y0 + ((window->font[1])-1);

		if(y1 > window->image_y1 ){
		if(window->scroll){                     // scrolling: text one line up, write to the last line
			tft_scroll_line(window);
			y0 = (window->font[1])*(window->cursor_y)+(window->image_y0);
			y1 = y0 + ((window->font[1])-1);
		}else{                                  // without scrolling: as before, from the start of the window
			y0 = window->image_y0;
			y1 = y0 + ((window->font[1])-1);
			window->cursor_y = 0;
		};
	};
	if(window->scroll){                         // text line -> frame memory line taking the scroll into account
		y0 = tft_scroll_y(window,y0);
		y1 = y0 + ((window->font[1])-1);
	};
	if(symvol >= 0x20){

	//symvol = symvol - 0x20;

  		tft_command(0x2A);
    	tft_data16(x0);
    	tft_data16(x1);
    	tft_command(0x2B);
    	tft_data16(y0);
    	tft_data16(y1);
    	tft_command(0x2C);


	tft_put_char(window, symvol);

	};

	window->cursor_x = (window->cursor_x) + 1;

};

///////////////////////////alpha//////////////////////////

void tft_terminal_aprint(struct tft_window *window,uint8_t symvol,uint8_t asymvol){

uint16_t x0,x1,y0,y1;

	 x0 = (window->font[0])*(window->cursor_x)+(window->image_x0);
	 x1 = x0 + ((window->font[0])-1);

		if(x1 > window->image_x1 ){	x0 = window->image_x0;
									x1 = x0 + ((window->font[0])-1);
									window->cursor_x = 0;
									window->cursor_y = window->cursor_y + 1;
								};

	y0 = (window->font[1])*(window->cursor_y)+(window->image_y0);
	y1 = y0 + ((window->font[1])-1);

		if(y1 > window->image_y1 ){
		if(window->scroll){                     // scrolling: text one line up, write to the last line
			tft_scroll_line(window);
			y0 = (window->font[1])*(window->cursor_y)+(window->image_y0);
			y1 = y0 + ((window->font[1])-1);
		}else{                                  // without scrolling: as before, from the start of the window
			y0 = window->image_y0;
			y1 = y0 + ((window->font[1])-1);
			window->cursor_y = 0;
		};
	};
	if(window->scroll){                         // text line -> frame memory line taking the scroll into account
		y0 = tft_scroll_y(window,y0);
		y1 = y0 + ((window->font[1])-1);
	};
	if(symvol >= 0x20){

	symvol = symvol - 0x20;

  		tft_command(0x2A);
    	tft_data16(x0);
    	tft_data16(x1);
    	tft_command(0x2B);
    	tft_data16(y0);
    	tft_data16(y1);
    	tft_command(0x2C);

    	 tft_write_char_alpha(window, symvol,asymvol);

	};

	window->cursor_x = (window->cursor_x) + 1;

};


//////////////////////////// decode UTF-8 ///////////////////////////

uint8_t* decode_utf8(uint8_t* buf,uint32_t* code_utf8){

    if (buf == NULL || code_utf8 == NULL || *buf == 0) return buf;
    uint32_t codepoint = 0;
    uint8_t   byte = *buf++,
    		  n_bytes = 0;
    *code_utf8 = 0;

    // n bytes ?

    if (!(byte&0x80)){codepoint = byte;
    }else if((byte>>5) == 0x06){codepoint = byte&0x1F;n_bytes = 1;
    }else if((byte>>4) == 0x0E){codepoint = byte&0x0F;n_bytes = 2;
    }else if((byte>>3) == 0x1E){codepoint = byte&0x07;n_bytes = 3;}

    // decode bytes
    for (uint8_t i = 0; i < n_bytes; i++){
        if ((*buf >> 6) != 0x02){codepoint = 0; break;};
        codepoint = (codepoint << 6) | ((*buf++) & 0x3F);
    };

    *code_utf8 = codepoint;
    return buf;
}

//////////////////////////// encode  UTF-8  ////////////////////////////

uint8_t* encode_utf8(uint8_t* buf,uint32_t* code_utf8){

	if (buf == NULL || code_utf8 == NULL || *buf == 0) return buf;
	uint32_t codepoint = *code_utf8;
    if (codepoint <= 0x7F) {
        *buf++ = codepoint;
    } else if (codepoint <= 0x7FF) {
    	*buf++ = 0xC0 | (codepoint >> 6);
    	*buf++ = 0x80 | (codepoint & 0x3F);
    } else if (codepoint <= 0xFFFF) {
    	*buf++ = 0xE0 | (codepoint >> 12);
    	*buf++ = 0x80 | ((codepoint >> 6) & 0x3F);
    	*buf++ = 0x80 | (codepoint & 0x3F);

    } else if (codepoint <= 0x10FFFF) {
    	*buf++ = 0xF0 | (codepoint >> 18);
    	*buf++ = 0x80 | ((codepoint >> 12) & 0x3F);
    	*buf++ = 0x80 | ((codepoint >> 6) & 0x3F);
    	*buf++ = 0x80 | (codepoint & 0x3F);
    };

    	return buf;
}

//---------------------- 32 bit  to char  --------------------//

const uint32_t tft_data_to_char[11] ={
	0,
	1,
	10,
	100,
	1000,
	10000,
	100000,
	1000000,
	10000000,
	100000000,
	1000000000,
};

/* Number -> len characters, right aligned, leading zeros printed as spaces (0 prints as "   0").
 * No division: Cortex-M0 has no divider, every / and % by a variable is a library call. The powers of ten come
 * from the table and a digit is found by at most 9 subtractions, so the whole conversion stays a few tens of cycles.
 * A value that does not fit in len digits prints as all nines (the old code printed a garbage character there). */
void tft_convert_data_to_char(uint8_t* buf, uint32_t data_to_char, uint8_t len){

 uint8_t i,numeral,symbol = 0x20;

	if(!len) return;
	if(len > 10) len = 10;                                        // tft_data_to_char: indexes 0..10

	if(len < 10 && data_to_char >= tft_data_to_char[len] * 10){   // wider than the field (len = 10 always fits a uint32)
		for(i = 0; i < len; i++) buf[i] = '9';
		return;
	}

	for(i = 0; i < len; i++){

		uint32_t del = tft_data_to_char[len - i];                 // 10^(len-1-i)
		numeral = 0;
		while(data_to_char >= del){ data_to_char -= del; numeral++; }

		if(numeral || del == 1) symbol = 0x30;                    // the last digit is always printed
		buf[i] = symbol + numeral;

	};
};

// ------------------------- Sprite ------------------------//


void tft_sprite_RGB565(struct tft_window *window,const struct tft_sprite *sprite){

	uint16_t x0,x1,y0,y1;
	uint32_t data_size = sprite->height * sprite->width ;
	const uint8_t* byte = sprite->pixeldata;
	uint8_t data1;

	x0 = window->image_x0 + sprite->x;
	y0 = window->image_y0 + sprite->y;
	x1 = x0 + sprite->width  -1;
	y1 = y0 + sprite->height -1;

	tft_command(0x2A);
	tft_data16(x0);
	tft_data16(x1);
	tft_command(0x2B);
	tft_data16(y0);
	tft_data16(y1);
	tft_command(0x2C);

	for(uint32_t i=0; i < data_size; i++){

			data1 = *byte++;
			TFT_BUS = *byte++;
			GPIOB->BRR =  tft_WR; // \_
			GPIOB->BSRR = tft_WR; // _/
			TFT_BUS = data1;
			GPIOB->BRR =  tft_WR;
			GPIOB->BSRR = tft_WR;

	};
};





//---------------------------- Widgets ----------------------//

#define FUNC 0x1b
#define SKIP 0x01                 // single byte (outside the FUNC command): skip the cell without drawing anything (cursor +1)
#define FUNCs(b) FUNC,b
#define SET_background 0x01
#define SET_font_color 0x02

#define SET_cursorX 0x03
#define SET_cursorXY 0x04
#define SET_cursorY 0x05

#define SAVE_background 0x10
#define LOAD_background 0x11
#define SAVE_color_font 0x12
#define LOAD_color_font 0x13
#define CALL_Widget_block 0x14
#define SAVE_cursorX 0x15
#define LOAD_cursorX 0x16
#define SAVE_cursorY 0x17
#define LOAD_cursorY 0x18
#define SAVE_cursorXY 0x19
#define LOAD_cursorXY 0x1A


#define fSET_background(a,b) FUNC,SET_background,a,b
#define fSET_font_color(a,b) FUNC,SET_font_color,a,b
#define fSET_cursorX(b)     FUNC,SET_cursorX,b
#define fSET_cursorXY(a,b) 	 FUNC,SET_cursorXY,a,b
#define fSAVE_background FUNC,SAVE_background
#define fLOAD_background FUNC,LOAD_background
#define fSAVE_color_font FUNC,SAVE_color_font
#define fLOAD_color_font FUNC,LOAD_color_font
#define fCALL_Widget_block(a) FUNC,CALL_Widget_block,a
#define fSAVE_cursorX FUNC,SAVE_cursorX
#define fLOAD_cursorX FUNC,LOAD_cursorX
#define fSAVE_cursorY FUNC,SAVE_cursorY
#define fLOAD_cursorY FUNC,LOAD_cursorY
#define fSAVE_cursorXY FUNC,SAVE_cursorXY
#define fLOAD_cursorXY FUNC,LOAD_cursorXY

#define SET_font8pt 0x06
#define SET_font18pt 0x07
#define SET_fontNumber 0x08
#define SET_fontNumber32 0x09
#define fSET_font8pt FUNC,SET_font8pt
#define fSET_font18pt FUNC,SET_font18pt
#define fSET_fontNumber FUNC,SET_fontNumber
#define fSET_fontNumber32 FUNC,SET_fontNumber32


#define SET_ON_ALPHA 0x0A
#define SET_OFF_ALPHA 0x0B
#define SET_SYMVOL 0x0C
#define SET_ENTER 0x0D

#define fSET_ON_ALPHA FUNC,SET_ON_ALPHA
#define fSET_OFF_ALPHA FUNC,SET_OFF_ALPHA
#define fSET_SYMVOL(a,b,c) FUNC,SET_SYMVOL,a,b,c
#define fSET_ENTER FUNC,SET_ENTER

#define TXT_DATA 0x1B
#define fSET_TXT_DATA(a) FUNC,TXT_DATA,a

#define IMAGE_RGB565 0x1C
#define fIMAGE_RGB565(a) FUNC,IMAGE_RGB565,a

#define CLEAR_TFT 0x1D
#define fCLEAR_TFT FUNC,CLEAR_TFT

// hardware scrolling of the window (see tft_scroll_enable): on / off
#define SCROLL_ON  0x1E
#define SCROLL_OFF 0x1F
#define fSCROLL_ON  FUNC,SCROLL_ON
#define fSCROLL_OFF FUNC,SCROLL_OFF
#define SCROLL_LINE 0x20          // scroll the window one line up, cursor to the start of the bottom line
#define fSCROLL_LINE FUNC,SCROLL_LINE
#define SCROLL_NEXT 0x21          // the same without clearing the line: the text must take the whole line (spaces too)
#define fSCROLL_NEXT FUNC,SCROLL_NEXT

// CAN frame viewer line (code_block of a dynamic widget): one line per frame, all text is written by widget_print_view_can:
//   [scroll without clearing] ID:02B D:8 7E 2F 5D 1E 50 BB E0 73 [spaces to the end of the line]
// ("ID:" and "D:" on a colored background; ID of 3 or 8 digits). The line is not cleared, so the text takes all window columns: spaces are printed.
// The buffer (screen_view_can_line) holds the ready beginning "[scroll] [background] ID: [background back]", the ID digits start at VIEW_CAN_ID_POS
#define VIEW_CAN_ID_POS    13          // position of the first ID digit: 2 (scroll) + 2 (SAVE) + 4 (SET) + 3 ("ID:") + 2 (LOAD)
#define VIEW_CAN_LINE_SIZE 64          // worst case about 57: 13 + 18 + data (up to 24) + spaces to the end of the line (up to 40 columns)
#define VIEW_CAN_COLOR_ID_HI 0x10      // background of "ID:": dark blue 0x1010
#define VIEW_CAN_COLOR_ID_LO 0x10
#define VIEW_CAN_COLOR_D_HI  0x03      // background of "D:":  dark green 0x0303
#define VIEW_CAN_COLOR_D_LO  0x03




void tft_print_widget(struct TFT_panel* panel, uint8_t num){

	uint8_t alpha = 0;
	uint8_t cursorX = 0;
	uint8_t cursorY = 0;
	const uint8_t *txt,*text;
	uint8_t max_widgets = panel->screens->n_widgets;
	if(max_widgets == 0 || num >= max_widgets) return;

	struct tft_widget*  widget = *(panel->screens->widgets + num);
	struct tft_window*  window =  widget->window;
	uint16_t background = window->color_background;
	uint16_t fontcolor =  window->color_font;

	text = widget->code_block;

	while (*text){

	 if (*text >= 0x20){

		tft_terminal_print(window,*text);

		}else if(*text == SKIP){

		tft_terminal_print(window,SKIP);      // < 0x20: the character is not drawn, the cursor advances (with wrap at the width)

		}else if(*text == FUNC){
			text++;
			switch (*text){

					case SET_cursorX:	text++;window->cursor_x = *text;break;
					case SET_cursorXY:	text++;window->cursor_x = *text;
					case SET_cursorY:	text++; window->cursor_y = *text; break;

					case SET_font_color:text++; window->color_font = *text++;
										window->color_font = window->color_font << 8;
										window->color_font = window->color_font | (*text);
										break;

					case SET_background: text++; window->color_background = *text++;
										 window->color_background = window->color_background << 8;
										 window->color_background = window->color_background | (*text);
										 break;

					case SET_font18pt:     window->font = console18pt;break;
					case SET_font8pt:      window->font = console8pt;break;
					case SET_fontNumber:   window->font = number20pt; break;
					case SET_fontNumber32: window->font = number32pt; break;

					case SET_ON_ALPHA:  alpha = 1;break;
					case SET_OFF_ALPHA: alpha = 0;break;

					case SET_SYMVOL: fontcolor = window->color_font;
									 text++;
									 window->color_font = *text++;
									 window->color_font = window->color_font << 8;
									 window->color_font = window->color_font | (*text++);
									 if(*text)tft_terminal_print(window,*text);
									 window->color_font = fontcolor;
									 break;

					case SET_ENTER: window->cursor_x = 0;
									window->cursor_y = window->cursor_y +1 ;
									break;

					case SAVE_background: background = window->color_background;break;
					case LOAD_background: window->color_background = background ;break;
					case SAVE_color_font: fontcolor = window->color_font ;break;
					case LOAD_color_font: window->color_font = fontcolor ;break;

					case CALL_Widget_block: text++;tft_print_widget(panel,*text);break;

					case SAVE_cursorX: cursorX = window->cursor_x; break;
					case LOAD_cursorX: window->cursor_x = cursorX; break;
					case SAVE_cursorY: cursorY = window->cursor_y; break;
					case LOAD_cursorY: window->cursor_y = cursorY; break;
					case SAVE_cursorXY:cursorX = window->cursor_x; cursorY = window->cursor_y;break;
					case LOAD_cursorXY:window->cursor_x = cursorX; window->cursor_y = cursorY; break;

					case TXT_DATA: text++;
								   txt = *(widget->text_block + (*text));
								   if(txt){ while(*txt){tft_terminal_print(window,*txt++);} }
								   break;
					case IMAGE_RGB565:
						 	 	 	text++;
						 	 	 	if(*text >= widget->n_images)break;
									tft_sprite_RGB565(window,*(widget->image_block + (*text)));
									break;
					case CLEAR_TFT: tft_fast_clear(window);break;
					case SCROLL_ON:  tft_scroll_enable(window); break;
					case SCROLL_OFF: tft_scroll_disable(window); break;
					case SCROLL_LINE: tft_scroll_line(window); break;
					case SCROLL_NEXT: tft_scroll_next(window); break;



					case 0:break;



				};
			};
		text++;
	};
};

/*---------- This procedure is used when the widget is first displayed. ---*/

void tft_build_widgets(struct TFT_panel* panel){

	const uint8_t* num_widget = panel->screens->build_widgets;
	uint8_t num,max_number = panel->screens->n_widgets;

	for(uint8_t i=0; i < panel->screens->n_build_widgets; i++){
		num = *(num_widget+i);
		if(num < max_number){tft_print_widget(panel,num);};
	};
};


/*-------------- This widget displays constantly changing data -------------*/


struct
w_data_to_char{
	uint32_t data;
	uint8_t* old_char;
	uint8_t* new_char;
	struct
	TFT_panel* panel;
	uint8_t  len;
	uint8_t  num_widget;
	uint8_t  status;
};

// Print data block

void widget_print_data(void* str){

	if(!str) return;

	struct w_data_to_char* txt;
	uint8_t stat = 0;
	txt = (struct w_data_to_char *) str;
	tft_convert_data_to_char(txt->new_char,txt->data,txt->len);
	for(uint8_t i=0;i<txt->len;i++){
		if(*(txt->old_char+i) != *(txt->new_char+i)){
			*(txt->old_char+i) = *(txt->new_char+i);
			  stat = 1;}
	};
	if(stat) tft_print_widget(txt->panel,txt->num_widget);

};


// print : TEMP_NO_DATA = "CAn" (no frames from the module), other values above TEMP_MAX = "---" (thermocouple break)

void widget_print_temp(void* str){

	if(!str) return;

	struct w_data_to_char* txt = (struct w_data_to_char *) str;
	uint8_t stat = 0;

	if(txt->data == TEMP_NO_DATA && txt->len >= 3){
		for(uint8_t i=0;i<txt->len;i++) *(txt->new_char+i) = 0x20;
		*(txt->new_char+txt->len-3) = NUMBER32_LETTER_C;
		*(txt->new_char+txt->len-2) = NUMBER32_LETTER_A;
		*(txt->new_char+txt->len-1) = NUMBER32_LETTER_N;
	}else if(txt->data > TEMP_MAX){
		for(uint8_t i=0;i<txt->len;i++) *(txt->new_char+i) = NUMBER32_DASH;
	}else{
		tft_convert_data_to_char(txt->new_char,txt->data,txt->len);
	}

	for(uint8_t i=0;i<txt->len;i++){
		if(*(txt->old_char+i) != *(txt->new_char+i)){
			*(txt->old_char+i) = *(txt->new_char+i);
			stat = 1;}
	}
	if(stat) tft_print_widget(txt->panel,txt->num_widget);
}




/*----------- The widget displays changing sprites depending on data ------ */

struct
animation_image{

	struct
	TFT_panel* 			panel;
	uint32_t			 data;
	uint8_t*   current_sprite;
	uint8_t  	   num_widget;
	uint8_t 		 old_data;
	uint8_t			 new_data;
	uint8_t  		   status;

};

void widget_sprite_on_off(void* sprite){

	if(!sprite) return;
	struct animation_image*
	img = (struct animation_image*) sprite;
	if(img->current_sprite == NULL) return;
	*(img->current_sprite) = img->data&0xff;
	tft_print_widget(img->panel,img->num_widget);
};


/*------- The widget changes text, background, etc. depending on the data --*/

struct change_txt{

	struct
	TFT_panel*	panel;
	uint32_t	data;
	uint8_t** 	txt_block;
	uint8_t 	n_txt_block;
	uint8_t  	num_widget;

};

void widget_txt_change(void* txt){

	if(!txt) return;
	struct change_txt* w_txt = (struct change_txt *)txt;
	if(w_txt->data >= w_txt->n_txt_block)return;
	if(w_txt->num_widget >= w_txt->panel->screens->n_widgets) return;

	struct tft_widget* widget = *(w_txt->panel->screens->widgets + (w_txt->num_widget));
	if(!widget || !(w_txt->txt_block) || *((w_txt->txt_block)+ w_txt->data) == NULL)return;

	widget->code_block = *((w_txt->txt_block)+ w_txt->data);
	tft_print_widget(w_txt->panel,w_txt->num_widget);
};


/*----Simple display of text on the screen, for dynamic mode ---*/

struct simple_txt{

	struct
	TFT_panel*	panel;
	uint8_t  	num_widget;

};
void widget_txt_simple(void* txt){

	if(!txt) return;
	struct simple_txt* w_txt = (struct simple_txt *)txt;
	if(w_txt->num_widget >= w_txt->panel->screens->n_widgets) return;
	tft_print_widget(w_txt->panel,w_txt->num_widget);
};


/*------------ Handling Dynamic Graphics Mode ------*/

void dynamic_build_widgets(struct TFT_panel* panel){

	const struct tft_screen *src = panel->screens;
	const uint8_t* num = src->dynamic_widgets;
	struct tft_widget *wid;

	for(uint8_t i=0;i < src->n_dynamic_widgets;i++ ){

		wid = *(src->widgets + *(num+i));
		if(wid == NULL || !wid->status) continue;
		wid->status--;                       // before drawing: a request set meanwhile by the process thread is not lost
		if(wid->func != NULL && wid->data != NULL) wid->func(wid->data);

	};

};

/*------------------ Widget: log of received CAN frames -----------------
 * Dynamic widget. The line buffer (code_block, see screen_view_can_line in tft_widgets.h) already holds the beginning of the line and the scroll command; the rest is written per frame:
 *   ID : 0x100  DLC:8
 *   20 20 20 20 20 20 20 20
 * and fSCROLL_LINE commands before each line. For each frame the function changes only the ID digits, the DLC digit and the data
 * bytes and calls tft_print_widget once. The text is always printed to the bottom line of the window.
 * An ID up to 0x7FF has 3 digits, larger has 8; the tail is written after the ID digits for each frame.
 * Bytes are separated by spaces if the window line holds 3*DLC-1 characters, otherwise they are packed. */

struct
w_view_can_frame{
	uint32_t id;
	uint8_t  ext;            // 1 - extended ID
	uint8_t  dlc;
	uint8_t  data[8];
	uint8_t* text;           // VIEW_CAN_LINE_SIZE buffer (RAM, this is the widget's code_block)
	struct
	TFT_panel* panel;
	uint8_t  num_widget;
};

static inline uint8_t tft_hex(uint8_t v){ v &= 0x0F; return v < 10 ? '0' + v : 'A' + v - 10; }

void widget_print_view_can(void* str){

	struct w_view_can_frame* f = (struct w_view_can_frame*)str;
	if(f == NULL || f->text == NULL || f->panel == NULL) return;

	struct tft_window* w = (*(f->panel->screens->widgets + f->num_widget))->window;
	uint8_t* b   = f->text;
	uint8_t* p;
	uint8_t  i;
	uint8_t  dlc = f->dlc > 8 ? 8 : f->dlc;
	uint8_t  nd  = (f->ext || f->id > 0x7FF) ? 8 : 3;   // an extended frame has 8 digits, even if ID <= 0x7FF
	uint8_t  cols = (w->image_x1 - w->image_x0 + 1) / w->font[0];

	// beginning of the line (scroll and "ID:" on a colored background) is already in the buffer. Write: ID digits, "D:" on a colored background, DLC, data,
	// then spaces to the end of the line (the line is not cleared on scroll, the whole row must be covered)
	uint8_t  n = 3;                       // cells used: "ID:"
	uint8_t* end = b + VIEW_CAN_LINE_SIZE - 1;
	p = b + VIEW_CAN_ID_POS;
	for(i = 0; i < nd; i++){ *p++ = tft_hex(f->id >> (4 * (nd - 1 - i))); n++; }
	*p++ = ' '; n++;
	*p++ = FUNC; *p++ = SET_background; *p++ = VIEW_CAN_COLOR_D_HI; *p++ = VIEW_CAN_COLOR_D_LO;
	*p++ = 'D'; *p++ = ':'; n += 2;
	*p++ = FUNC; *p++ = LOAD_background;
	*p++ = '0' + dlc; n++;
	if(dlc){
		uint8_t spaced = (cols >= nd + 7 + 3 * dlc);   // "ID:" + ID + space + "D:" + DLC + bytes with spaces
		for(i = 0; i < dlc; i++){
			if(spaced){ *p++ = ' '; n++; }
			*p++ = tft_hex(f->data[i] >> 4);
			*p++ = tft_hex(f->data[i]);
			n += 2;
		}
	}
	while((n % cols) != 0 && p < end){ *p++ = ' '; n++; }   // pad with spaces to the end of the line
	*p = 0;
	tft_print_widget(f->panel, f->num_widget);
}

/*----------------------- Menu widget -----------------*/

struct Menu_block{

	struct
	TFT_panel*	 panel;
	struct tft_window*     off_block;
	struct tft_window*     on_block;
	uint8_t 		current_widget;
	uint8_t 	 	new_widget;


};

void widget_menu_type1(void* m){

	if(!m) return;
	struct Menu_block* menu = (struct Menu_block *)m;

	if(menu->current_widget >= menu->panel->screens->n_widgets ||
	   menu->new_widget >= menu->panel->screens->n_widgets) return;

	struct tft_widget* curr_widget = *(menu->panel->screens->widgets + (menu->current_widget));
	struct tft_widget* new_widget = *(menu->panel->screens->widgets + (menu->new_widget));

	if(curr_widget == NULL || new_widget == NULL) return;

		if(menu->current_widget != menu->new_widget){

			curr_widget->window = menu->off_block;
			tft_print_widget(menu->panel,menu->current_widget);
			menu->current_widget = menu->new_widget;

		};

	new_widget->window = menu->on_block;
	tft_print_widget(menu->panel,menu->new_widget);


};






















//-----------------------------------------------------------------------//
/*
 *
struct tft_window {
	uint16_t image_x0;
	uint16_t image_y0;
	uint16_t image_x1;
	uint16_t image_y1;
	uint16_t cursor_x;
	uint16_t cursor_y;
	uint16_t color_font;
	uint16_t color_background;
	const uint8_t *font;
};
 *
 *
 *
 * */
uint8_t mask_alfa[]={

		//28 @288 '(' (9 pixels wide)
			0b00000001, 0b10000000, //        ##
			0b00000111, 0b10000000, //      ####
			0b00011110, 0b00000000, //    ####
			0b00011000, 0b00000000, //    ##
			0b00110000, 0b00000000, //   ##
			0b01100000, 0b00000000, //  ##
			0b01100000, 0b00000000, //  ##
			0b11000000, 0b00000000, // ##
			0b11000000, 0b00000000, // ##
			0b11000000, 0b00000000, // ##
			0b11000000, 0b00000000, // ##
			0b11000000, 0b00000000, // ##
			0b11000000, 0b00000000, // ##
			0b11000000, 0b00000000, // ##
			0b11000000, 0b00000000, // ##
			0b01100000, 0b00000000, //  ##
			0b01100000, 0b00000000, //  ##
			0b00110000, 0b00000000, //   ##
			0b00011000, 0b00000000, //    ##
			0b00011110, 0b00000000, //    ####
			0b00000111, 0b10000000, //      ####
			0b00000001, 0b10000000, //        ##
			0b00000000, 0b00000000, //
			0b00000000, 0b00000000, //

			//29 @336 ')' (9 pixels wide)
			0b11000000, 0b00000000, // ##
			0b11110000, 0b00000000, // ####
			0b00111100, 0b00000000, //   ####
			0b00001100, 0b00000000, //     ##
			0b00000110, 0b00000000, //      ##
			0b00000011, 0b00000000, //       ##
			0b00000011, 0b00000000, //       ##
			0b00000001, 0b10000000, //        ##
			0b00000001, 0b10000000, //        ##
			0b00000001, 0b10000000, //        ##
			0b00000001, 0b10000000, //        ##
			0b00000001, 0b10000000, //        ##
			0b00000001, 0b10000000, //        ##
			0b00000001, 0b10000000, //        ##
			0b00000001, 0b10000000, //        ##
			0b00000011, 0b00000000, //       ##
			0b00000011, 0b00000000, //       ##
			0b00000110, 0b00000000, //      ##
			0b00001100, 0b00000000, //     ##
			0b00111100, 0b00000000, //   ####
			0b11110000, 0b00000000, // ####
			0b11000000, 0b00000000, // ##
			0b00000000, 0b00000000, //
			0b00000000, 0b00000000, //

};


#if 0   /* unfinished: it only sets the window, nothing is drawn yet. Enable when the oval is implemented. */
void window_oval(struct tft_window* win,uint8_t bits){

	uint16_t nX = win->image_x1 > win->image_x0? win->image_x1 - win->image_x0 :
												 win->image_x0 - win->image_x1 ;
	uint16_t nY = win->image_y1 > win->image_y0? win->image_y1 - win->image_y0 :
												 win->image_y0 - win->image_y1 ;
	tft_set_window(win);







};
#endif


































//------------------------



#endif /* INC_TFT_PANEL_8BIT_H_ */
