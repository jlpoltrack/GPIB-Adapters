#ifndef TRACE_H_
#define TRACE_H_

#include <stdbool.h>

/* Bus trace on the board's UART (board_trace_putc()): one line per finished GPIB job, and front-end events
 * (trace_note()) between them */

void trace_init(void);
void trace_enable(bool on);
bool trace_enabled(void);
void trace_task(void); /* from the main loop: feeds the UART */
/* a line, with the time, if on. vsnprintf: LANGPIB-only callers (VXI-11); a USB board calling it breaks its link */
void trace_note(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#endif /* TRACE_H_ */
