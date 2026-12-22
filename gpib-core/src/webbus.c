#include <string.h>
#include "webbus.h"
#include "gpib_bus.h"
#include "instr.h"
#include "board.h"

#define IDN_TMO_MS   1000u
#define WRITE_TMO_MS 2000u /* per byte the listener takes (GPIB_BYTE_TMO) */
#define READ_TMO_MS  3000u
#define QUEUE_MS     5000u /* a job not started by then waits behind another client's bus hold: given up */

enum { S_IDLE, S_WRITE, S_READ, S_UNADDR };

static webbus_result_t s_res;
static uint8_t         s_state, s_dev; /* s_dev: the scan's instrument being asked */
static gpib_job_t      s_job;
static uint32_t        s_since;
static bool            s_held; /* the job was given up waiting for the bus */

const webbus_result_t *webbus_result(void)
{
	return &s_res;
}

static uint8_t wb_status(gpib_status_t st)
{
	if (s_held)
		return WB_BUSY;
	return (st == GPIB_OK) ? WB_OK : (st == GPIB_NO_LISTENER) ? WB_NO_LISTENER : (st == GPIB_TIMEOUT) ? WB_TIMEOUT
	     : WB_FAILED;
}

static void submit(uint8_t op, uint16_t addr, uint8_t flags, uint8_t *buf, uint16_t len, uint32_t tmo)
{
	s_job = (gpib_job_t){ .op = op, .addr = addr, .flags = flags, .term = '\n', .buf = buf, .len = len,
	                      .timeout_ms = tmo };
	s_since = board_millis();
	s_held = false;
	if (!gpib_submit(&s_job, GPIB_OWNER_WEB))
		s_job.status = GPIB_ABORTED; /* can't happen: one job at a time */
}

/* a query's write keeps the bus (no END) so no other front end's job comes between it and the read */
static void write_to(uint16_t addr, const char *s, uint16_t len, bool then_read)
{
	s_state = S_WRITE;
	gpib_ren(true); /* as the other front ends: a VXI-11 client may have left it false */
	submit(GPIB_OP_WRITE, addr, (uint8_t)(GPIB_EOI | GPIB_BYTE_TMO | (then_read ? 0 : GPIB_END)),
	       (uint8_t *)(uintptr_t)s, len, WRITE_TMO_MS);
}

/* the scan's next instrument to ask *IDN?, or the end of the scan */
static void next_idn(void)
{
	static const char idn[] = "*IDN?\n";
	if (!s_res.idn || (s_dev >= s_res.ndev)) {
		s_state = S_IDLE;
		return;
	}
	write_to(s_res.dev[s_dev].addr, idn, sizeof(idn) - 1, true);
}

bool webbus_scan(bool idn)
{
	if (s_state != S_IDLE)
		return false;
	memset(&s_res, 0, sizeof(s_res));
	s_res.scan = true;
	s_res.idn = idn;
	if (!instr_ready()) { /* start-up still owns the bus */
		s_res.status = WB_NOT_READY;
		return true;
	}
	uint8_t found[30];
	int n = gpib_scan(found, sizeof(found));
	if (n < 0) {
		s_res.status = WB_BUSY;
		return true;
	}
	s_res.ndev = (uint8_t)n;
	for (int i = 0; i < n; i++) {
		s_res.dev[i].addr = found[i];
		s_res.dev[i].status = WB_FAILED; /* not asked */
	}
	s_dev = 0;
	next_idn();
	return true;
}

bool webbus_send(uint16_t addr, const char *cmd, bool read)
{
	if (s_state != S_IDLE)
		return false;
	memset(&s_res, 0, sizeof(s_res));
	s_res.addr = addr;
	s_res.read = read;
	uint16_t n = (uint16_t)strnlen(cmd, WEBBUS_CMD_MAX);
	memcpy(s_res.cmd, cmd, n);
	if (!instr_ready()) {
		s_res.status = WB_NOT_READY;
		return true;
	}
	s_res.cmd[n++] = '\n';
	write_to(addr, s_res.cmd, n, read);
	return true;
}

/* an *IDN? answer as text: printable ASCII, trailing white space dropped */
static void keep_id(char *dst, const uint8_t *src, uint16_t n)
{
	uint16_t k = 0;
	for (uint16_t i = 0; (i < n) && (k < WEBBUS_ID_MAX); i++)
		if ((src[i] >= 0x20) && (src[i] < 0x7F))
			dst[k++] = (char)src[i];
	while (k && (dst[k - 1] == ' '))
		k--;
	dst[k] = '\0';
}

/* the read has ended (st): store it, unaddress if the message went on past the buffer */
static void read_done(gpib_status_t st)
{
	if (s_res.scan) {
		s_res.dev[s_dev].status = wb_status(st);
		if (st == GPIB_OK)
			keep_id(s_res.dev[s_dev].id, (const uint8_t *)s_res.reply, s_job.done);
	} else {
		s_res.status = wb_status(st);
		s_res.reply_len = s_job.done;
		s_res.reply[s_job.done] = '\0';
	}
	if ((st == GPIB_OK) && !s_job.end) {
		s_state = S_UNADDR;
		submit(GPIB_OP_UNADDRESS, 0, 0, NULL, 0, 1000);
		return;
	}
	s_dev++;
	s_state = S_IDLE;
	if (s_res.scan)
		next_idn();
}

bool webbus_run(void)
{
	if (s_state == S_IDLE)
		return true;
	if (s_job.status == GPIB_PENDING) {
		if (!gpib_queued(&s_job) || ((board_millis() - s_since) < QUEUE_MS))
			return false; /* running jobs end by their own timeouts */
		gpib_abort(&s_job);
		s_held = true;
	}
	gpib_status_t st = s_job.status;
	switch (s_state) {
	case S_WRITE:
		if ((st == GPIB_OK) && (s_res.scan || s_res.read)) {
			s_state = S_READ;
			uint16_t max = s_res.scan ? WEBBUS_ID_MAX : WEBBUS_REPLY_MAX;
			submit(GPIB_OP_READ, s_res.scan ? s_res.dev[s_dev].addr : s_res.addr, GPIB_TERM, (uint8_t *)s_res.reply, max,
			       s_res.scan ? IDN_TMO_MS : READ_TMO_MS);
		} else if (s_res.scan) {
			s_res.dev[s_dev++].status = wb_status(st);
			if (s_held) { /* every other one would wait as long */
				s_res.status = WB_BUSY;
				s_state = S_IDLE;
			} else {
				next_idn();
			}
		} else {
			s_res.status = wb_status(st);
			s_state = S_IDLE;
		}
		break;
	case S_READ:
		read_done(st);
		break;
	default: /* S_UNADDR */
		s_dev++;
		s_state = S_IDLE;
		if (s_res.scan)
			next_idn();
		break;
	}
	return s_state == S_IDLE;
}

void webbus_cancel(void)
{
	if (s_state == S_IDLE)
		return;
	gpib_abort(&s_job); /* the bus unaddresses on its own */
	s_res.status = WB_FAILED;
	s_state = S_IDLE;
}
