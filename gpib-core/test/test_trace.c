/* Host tests for the bus trace (make test): every job owner gets its own name; notes */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "trace.h"
#include "gpib_bus.h"
#include "board.h"

static void (*s_hook)(const gpib_job_t *job);
static char s_out[4096];
static unsigned s_len;
static bool s_busy; /* the UART takes nothing */

void gpib_set_trace(void (*fn)(const gpib_job_t *job)) { s_hook = fn; }
uint32_t board_millis(void) { return 42; }
void board_trace_init(void) {}
bool board_trace_putc(uint8_t c)
{
	if (s_busy)
		return false;
	if (s_len + 1 < sizeof(s_out))
		s_out[s_len++] = (char)c;
	return true;
}

static void traced(uint8_t owner, const char *expect)
{
	gpib_job_t j = { .op = GPIB_OP_GET, .addr = 5, .status = GPIB_OK, .owner = owner };
	s_len = 0;
	s_hook(&j);
	trace_task();
	s_out[s_len] = '\0';
	if (strcmp(s_out, expect))
		fprintf(stderr, "trace: \"%s\", expected \"%s\"\n", s_out, expect);
	assert(!strcmp(s_out, expect));
}

int main(void)
{
	trace_init();
	trace_enable(true);
	assert(s_hook);
	trace_task(); /* "trace on" */
	traced(GPIB_OWNER_TMC, "42 TMC get 5 ok\r\n");
	traced(GPIB_OWNER_CDC, "42 CDC get 5 ok\r\n");
	traced(GPIB_OWNER_VXI, "42 VXI get 5 ok\r\n");
	traced(GPIB_OWNER_RAW, "42 RAW get 5 ok\r\n");
	traced(GPIB_OWNER_PX_NET, "42 PXN get 5 ok\r\n");
	traced(GPIB_OWNER_PRIO, "42 PRI get 5 ok\r\n");
	traced(GPIB_OWNER_BUS, "42 BUS get 5 ok\r\n");

	/* a slow UART: lines that don't fit are dropped whole, and counted before the next one */
	s_len = 0;
	s_busy = true;
	for (int i = 0; i < 100; i++) {
		trace_note("note %02d", i); /* "42 note 00\r\n": 12 bytes, 85 fit in the ring */
		trace_task();
	}
	s_busy = false;
	trace_task();
	trace_note("after");
	trace_task();
	s_out[s_len] = '\0';
	assert(!strncmp(s_out, "42 note 00\r\n", 12));
	assert(strstr(s_out, "42 note 84\r\n") && !strstr(s_out, "note 85"));
	assert(strstr(s_out, "42 note 84\r\n(15 trace lines dropped: UART too slow)\r\n42 after\r\n"));

	/* notes: with the time, only while the trace is on */
	s_len = 0;
	trace_note("VXI #%u open %s", 2u, "core");
	trace_task();
	s_out[s_len] = '\0';
	assert(!strcmp(s_out, "42 VXI #2 open core\r\n"));
	trace_enable(false);
	s_len = 0;
	trace_note("hidden");
	trace_task();
	assert(s_len == 0);
	puts("trace: all tests passed");
	return 0;
}
