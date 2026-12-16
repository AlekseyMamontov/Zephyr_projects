/* Message terminal of the panel: printk() output goes into a ring buffer instead of a UART.
 *
 * arch_printk_char_out() is a weak function of Zephyr (lib/os/printk.c); defining it here makes every printk
 * character land in the buffer from the very start, the boot banner included. printk may be called from any
 * thread or interrupt, so the buffer is written with interrupts locked; only the interface thread reads it
 * and draws (see the terminal screen in panel.c). The oldest text is overwritten when the buffer is full. */
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include "terminal.h"

#define TERMINAL_BUFFER_SIZE CONFIG_PANEL_TERMINAL_BUFFER_SIZE
#define TERMINAL_BUFFER_MASK (TERMINAL_BUFFER_SIZE - 1)

BUILD_ASSERT((TERMINAL_BUFFER_SIZE & TERMINAL_BUFFER_MASK) == 0,
	     "CONFIG_PANEL_TERMINAL_BUFFER_SIZE must be a power of two");

static char terminal_buffer[TERMINAL_BUFFER_SIZE];
static volatile uint32_t terminal_write_count;    /* characters written since start */

int arch_printk_char_out(int character)
{
	unsigned int key = irq_lock();

	terminal_buffer[terminal_write_count & TERMINAL_BUFFER_MASK] = (char)character;
	terminal_write_count = terminal_write_count + 1;
	irq_unlock(key);
	return character;
}

uint32_t terminal_first_line_position(void)
{
	uint32_t count = terminal_write_count;
	uint32_t position;

	if (count <= TERMINAL_BUFFER_SIZE) {
		return 0;                                 /* nothing was overwritten yet */
	}

	/* the oldest kept character is usually in the middle of a line: start after its end */
	for (position = count - TERMINAL_BUFFER_SIZE; position != count; position++) {
		if (terminal_buffer[position & TERMINAL_BUFFER_MASK] == '\n') {
			return position + 1;
		}
	}
	return count - TERMINAL_BUFFER_SIZE;
}

int terminal_read_character(uint32_t *position)
{
	uint32_t count = terminal_write_count;
	char character;

	if (*position == count) {
		return -1;
	}
	if (count - *position > TERMINAL_BUFFER_SIZE) {
		*position = count - TERMINAL_BUFFER_SIZE; /* the reader fell behind: skip the lost text */
	}

	character = terminal_buffer[*position & TERMINAL_BUFFER_MASK];

	if (terminal_write_count - *position > TERMINAL_BUFFER_SIZE) {
		*position = terminal_write_count - TERMINAL_BUFFER_SIZE; /* overwritten while being read */
		return -1;
	}

	*position = *position + 1;
	return (uint8_t)character;
}
