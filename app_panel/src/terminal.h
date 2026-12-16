/* Message terminal of the panel: everything printed with printk() is kept in a ring buffer (src/terminal.c)
 * and shown on the terminal screen (key UP on the main screen). */
#ifndef PANEL_TERMINAL_H_
#define PANEL_TERMINAL_H_

#include <stdint.h>

/* Position (count of characters since start) of the oldest complete line still kept in the buffer */
uint32_t terminal_first_line_position(void);

/* Next character after *position, or -1 when nothing new. Characters already overwritten are skipped. */
int terminal_read_character(uint32_t *position);

#endif /* PANEL_TERMINAL_H_ */
