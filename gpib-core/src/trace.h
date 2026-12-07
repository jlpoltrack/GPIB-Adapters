#ifndef TRACE_H_
#define TRACE_H_

#include <stdbool.h>

/* Bus trace on the board's UART (board_trace_putc()): one line per finished GPIB job, and front-end events
 * (trace_note()) between them */

void trace_init(void);
void trace_enable(bool on);
bool trace_enabled(void);
void trace_task(void); /* from the main loop: feeds the UART */
void trace_note(const char *fmt, ...) __attribute__((format(printf, 1, 2))); /* a line, with the time, if on */

#endif /* TRACE_H_ */
