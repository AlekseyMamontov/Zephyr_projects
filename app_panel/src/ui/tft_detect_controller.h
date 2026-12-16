/* Display controller auto-detect (CONFIG_TFT_CONTROLLER_AUTODETECT).
 *
 * The controller ID is read over the RD line (PB3) while the data bus PA0..PA7 is switched to input:
 *   D3h (Read ID4): ILI9486 00 94 86, ILI9488 00 94 88, ST7796S 00 77 96
 *   BFh (Device Code Read, after B0h = 00h): R61581 01 22 15 81
 * The first byte after a read command is a dummy byte and is skipped.
 * A module whose RD pin is tied high on the module itself answers nothing: then the controller chosen
 * at build time (Kconfig "TFT display controller") is used. The result is printed with printk (terminal). */
#ifndef TFT_DETECT_CONTROLLER_H_
#define TFT_DETECT_CONTROLLER_H_

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

struct tft_controller_description{
	const char*    name;
	const uint8_t* init_sequence;
};

static const struct tft_controller_description tft_controller_r61581    = { "R61581",      init_r61581  };
static const struct tft_controller_description tft_controller_r61581_v2 = { "R61581 (v2)", r61581_v2    };
static const struct tft_controller_description tft_controller_ili9486   = { "ILI9486",     init_ili9486 };
static const struct tft_controller_description tft_controller_ili9488   = { "ILI9488",     init_ili9488 };
static const struct tft_controller_description tft_controller_st7796s   = { "ST7796S",     init_st7796s };

/* Controller chosen at build time (Kconfig "TFT display controller") */
static const struct tft_controller_description* tft_controller_build_time_choice(void){
#if defined(CONFIG_TFT_CONTROLLER_ILI9486)
	return &tft_controller_ili9486;
#elif defined(CONFIG_TFT_CONTROLLER_ILI9488)
	return &tft_controller_ili9488;
#elif defined(CONFIG_TFT_CONTROLLER_ST7796S)
	return &tft_controller_st7796s;
#elif defined(CONFIG_TFT_CONTROLLER_R61581_V2)
	return &tft_controller_r61581_v2;
#else
	return &tft_controller_r61581;
#endif
}

#if defined(CONFIG_TFT_CONTROLLER_AUTODETECT)

/* Hardware reset of the controller (RST, PB7): its registers are in the default state before the ID is read */
static void tft_hardware_reset(void){
	GPIOB->BSRR = tft_RD|tft_WR|tft_RS|tft_CS;
	GPIOB->BRR  = tft_RST;
	k_busy_wait(20);                         // reset pulse, at least 10 us
	GPIOB->BSRR = tft_RST;
	k_msleep(120);                           // ready for commands after reset
}

/* One data byte from the controller: RD low, the controller drives the bus, the value is latched while RD is low */
static uint8_t tft_read_data_byte(void){
	uint8_t value;

	GPIOB->BRR  = tft_RD;
	k_busy_wait(1);                          // read access time (well above the ~0.4 us the controllers need)
	value = (uint8_t)(GPIOA->IDR & 0xFF);
	GPIOB->BSRR = tft_RD;
	k_busy_wait(1);
	return value;
}

/* Send a read command and read `count` bytes after the dummy byte */
static void tft_read_register(uint8_t command, uint8_t* buffer, uint8_t count){
	uint32_t pull_saved = GPIOA->PUPDR;

	GPIOB->BRR = tft_CS;
	tft_command(command);                                  // RS goes back high: data phase
	GPIOA->PUPDR = (pull_saved & ~0xFFFFu) | 0xAAAAu;      // PA0..PA7 pull-down: a bus nobody drives reads 0
	GPIOA->MODER &= ~0xFFFFu;                              // PA0..PA7 input
	(void)tft_read_data_byte();                            // dummy byte
	for(uint8_t index = 0; index < count; index++){
		buffer[index] = tft_read_data_byte();
	}
	GPIOA->MODER |= 0x5555u;                               // PA0..PA7 output again
	GPIOA->PUPDR = pull_saved;
	GPIOB->BSRR = tft_CS;
}

/* Read the ID, choose the controller, print the result. Returns the controller whose init sequence must be sent. */
static const struct tft_controller_description* tft_detect_controller(void){

	const struct tft_controller_description* build_time_choice = tft_controller_build_time_choice();
	const struct tft_controller_description* detected = NULL;
	uint8_t identifier_d3[3];
	uint8_t identifier_bf[4];

	tft_hardware_reset();

	tft_read_register(0xD3, identifier_d3, sizeof(identifier_d3));
	if(identifier_d3[1] == 0x94 && identifier_d3[2] == 0x86)      detected = &tft_controller_ili9486;
	else if(identifier_d3[1] == 0x94 && identifier_d3[2] == 0x88) detected = &tft_controller_ili9488;
	else if(identifier_d3[1] == 0x77 && identifier_d3[2] == 0x96) detected = &tft_controller_st7796s;

	if(detected){
		printk("Display %s (detected)\n", detected->name);
		return detected;
	}

	GPIOB->BRR = tft_CS;
	tft_command(0xB0);                                     // R61581: manufacturer command access, needed to read BFh
	tft_data8(0x00);
	GPIOB->BSRR = tft_CS;
	tft_read_register(0xBF, identifier_bf, sizeof(identifier_bf));

	if(identifier_bf[2] == 0x15 && identifier_bf[3] == 0x81){
		// R61581: keep the second init sequence when it was chosen at build time
		detected = (build_time_choice == &tft_controller_r61581_v2) ? build_time_choice : &tft_controller_r61581;
		printk("Display %s (detected)\n", detected->name);
		return detected;
	}

	// unknown answer: the raw bytes help to add a sequence for a new clone
	printk("Display %s (default)\n", build_time_choice->name);
	printk("        D3 %02X %02X %02X BF %02X %02X %02X %02X\n", identifier_d3[0], identifier_d3[1], identifier_d3[2],
	       identifier_bf[0], identifier_bf[1], identifier_bf[2], identifier_bf[3]);
	return build_time_choice;
}

#else

static const struct tft_controller_description* tft_detect_controller(void){
	const struct tft_controller_description* build_time_choice = tft_controller_build_time_choice();

	printk("Display %s (default)\n", build_time_choice->name);
	return build_time_choice;
}

#endif /* CONFIG_TFT_CONTROLLER_AUTODETECT */

#endif /* TFT_DETECT_CONTROLLER_H_ */
