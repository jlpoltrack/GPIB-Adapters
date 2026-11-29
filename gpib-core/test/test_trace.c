/* Host tests for the bus trace (make test): every job owner gets its own name */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "trace.h"
#include "gpib_bus.h"
#include "board.h"

static void (*s_hook)(const gpib_job_t *job);
static char s_out[4096];
static unsigned s_len;

void gpib_set_trace(void (*fn)(const gpib_job_t *job)) { s_hook = fn; }
uint32_t board_millis(void) { return 42; }
void board_trace_init(void) {}
bool board_trace_putc(uint8_t c)
{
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
	puts("trace: all tests passed");
	return 0;
}
