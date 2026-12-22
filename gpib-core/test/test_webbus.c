/* Host tests for the web page's bus tools: scan, *IDN?, write and query on simulated instruments (make test) */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "webbus.h"
#include "gpib_bus.h"
#include "gpib_sim.h"
#include "instr.h"

/* --- fakes -------------------------------------------------------------------------------------------- */

uint16_t gpib_addr = 5;
static bool s_ready = true;
bool instr_ready(void) { return s_ready; }

/* --- helpers ------------------------------------------------------------------------------------------ */

static void setup(void)
{
	sim_reset();
	gpib_init();
	s_ready = true;
}

static void answer_idn(sim_dev_t *d) { sim_answer(d, "ACME,M1,42,1.0\n", true); }
static void answer_volt(sim_dev_t *d) { sim_answer(d, "+1.25E-3\n", true); }

static char s_long[200]; /* the simulated talker holds 256 bytes */
static void answer_long(sim_dev_t *d) { sim_answer(d, s_long, true); }

static const webbus_result_t *run(void)
{
	for (int i = 0; i < 2000000; i++) {
		sim_now_us += 20; /* the main loop's other work: the 5 s queue limit comes within the loop */
		gpib_task();
		if (webbus_run())
			return webbus_result();
	}
	assert(0);
	return NULL;
}

/* --- tests -------------------------------------------------------------------------------------------- */

static void test_scan(void)
{
	setup();
	sim_dev_t *a = sim_add(3, -1), *b = sim_add(22, -1);
	a->on_message = answer_idn;
	assert(webbus_scan(false));
	const webbus_result_t *r = run();
	assert((r->status == WB_OK) && r->scan && (r->ndev == 2) && (r->dev[0].addr == 3) && (r->dev[1].addr == 22));
	assert(!a->messages && !b->messages); /* listeners only: nothing sent */

	assert(webbus_scan(true));
	r = run();
	assert((r->ndev == 2) && (r->dev[0].status == WB_OK) && !strcmp(r->dev[0].id, "ACME,M1,42,1.0"));
	assert((r->dev[1].status == WB_TIMEOUT) && !r->dev[1].id[0] && (b->messages == 1)); /* asked, never talked */

	setup();
	assert(webbus_scan(true) && (run()->ndev == 0));
}

static void test_send(void)
{
	setup();
	sim_dev_t *d = sim_add(7, -1);
	d->on_message = answer_volt;
	assert(webbus_send(7, "MEAS:VOLT?", true));
	assert(!webbus_send(7, "X", true) && !webbus_scan(false)); /* one at a time */
	const webbus_result_t *r = run();
	assert((r->status == WB_OK) && (r->reply_len == 9) && !strcmp(r->reply, "+1.25E-3\n"));
	assert(!strcmp(r->cmd, "MEAS:VOLT?\n") && (d->in_len == 11) && d->in_eoi[10]); /* LF with EOI */

	d->in_len = 0;
	assert(webbus_send(7, "*RST", false));
	r = run();
	assert((r->status == WB_OK) && !r->read && !r->reply_len && !memcmp(d->in, "*RST\n", 5));

	assert(webbus_send(9, "*IDN?", true));
	assert(run()->status == WB_NO_LISTENER);

	sim_dev_t *s = sim_add(9, 12);
	s->on_message = answer_volt;
	assert(webbus_send(GPIB_ADDR(9, 12), "V?", true) && !strcmp(run()->reply, "+1.25E-3\n"));
	assert(webbus_send(GPIB_ADDR(9, 13), "V?", true) && (run()->status == WB_NO_LISTENER));
}

/* an answer longer than the buffer (an ID's 64 bytes): kept to its size, the talker unaddressed, the bus free */
static void test_long_reply(void)
{
	setup();
	memset(s_long, 'x', sizeof(s_long) - 2);
	s_long[sizeof(s_long) - 2] = '\n';
	sim_dev_t *d = sim_add(7, -1);
	d->on_message = answer_long;
	assert(webbus_scan(true));
	const webbus_result_t *r = run();
	assert((r->dev[0].status == WB_OK) && (strlen(r->dev[0].id) == WEBBUS_ID_MAX) && !d->talker);
	d->on_message = answer_volt;
	assert(webbus_send(7, "V?", true) && !strcmp(run()->reply, "+1.25E-3\n"));
}

static void test_not_ready(void)
{
	setup();
	sim_add(7, -1);
	s_ready = false; /* start-up owns the bus */
	assert(webbus_scan(false) && (run()->status == WB_NOT_READY));
	assert(webbus_send(7, "*IDN?", true) && (run()->status == WB_NOT_READY) && !strcmp(webbus_result()->cmd, "*IDN?"));
}

/* another client holds the bus (a message left open): the web job gives up as busy; cancel frees the slot */
static void test_held_and_cancel(void)
{
	static uint8_t part[] = "VOLT 1";
	setup();
	sim_add(7, -1);
	gpib_job_t j = { .op = GPIB_OP_WRITE, .addr = 7, .buf = part, .len = 3, .timeout_ms = 1000 }; /* no END */
	assert(gpib_run(&j, GPIB_OWNER_VXI) == GPIB_OK && gpib_holds_bus(GPIB_OWNER_VXI));
	assert(webbus_scan(false) && (run()->status == WB_BUSY)); /* gpib_scan refuses */
	assert(webbus_send(7, "*IDN?", true));
	assert((run()->status == WB_BUSY) && gpib_holds_bus(GPIB_OWNER_VXI)); /* the hold is untouched */
	gpib_abort(&j);

	assert(webbus_send(7, "*IDN?", true));
	webbus_cancel();
	assert(webbus_result()->status == WB_FAILED && webbus_run());
	for (int i = 0; i < 100000; i++)
		gpib_task();
	assert(webbus_send(7, "X", false) && (run()->status == WB_OK));
}

int main(void)
{
	test_scan();
	test_send();
	test_long_reply();
	test_not_ready();
	test_held_and_cancel();
	puts("webbus: all tests passed");
	return 0;
}
