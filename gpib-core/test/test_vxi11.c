/* Host tests for the VXI-11 server: hand-built RPC records against simulated instruments (make test) */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "vxi11.h"
#include "xdr.h"
#include "gpib_bus.h"
#include "gpib_phy.h"
#include "gpib_sim.h"
#include "board.h"
#include "settings.h"

/* --- fakes -------------------------------------------------------------------------------------------- */

uint16_t gpib_addr = 5;
settings_t settings;
void board_led_busy(bool busy) { (void)busy; }
void trace_note(const char *fmt, ...) { (void)fmt; }

/* the interrupt channel shim: records what vxi11.c asks of it */
static struct {
	vxi_conn_t *c;
	uint32_t    ip;
	uint16_t    port;
	bool        open, refuse;
	int         opens, closes, nrec;
	uint8_t     rec[16][128];
	uint32_t    len[16];
} s_intr;

bool vxi_intr_open(vxi_conn_t *c, uint32_t ip, uint16_t port)
{
	assert(!s_intr.open || (s_intr.c != c));
	if (s_intr.refuse)
		return false;
	s_intr.c = c;
	s_intr.ip = ip;
	s_intr.port = port;
	s_intr.open = true;
	s_intr.opens++;
	return true;
}

bool vxi_intr_send(vxi_conn_t *c, const uint8_t *rec, uint32_t len)
{
	assert(s_intr.open && (c == s_intr.c) && (s_intr.nrec < 16) && (len <= 128));
	memcpy(s_intr.rec[s_intr.nrec], rec, len);
	s_intr.len[s_intr.nrec++] = len;
	return true;
}

void vxi_intr_close(vxi_conn_t *c)
{
	assert(s_intr.open && (c == s_intr.c));
	s_intr.open = false;
	s_intr.closes++;
}

/* --- RPC client ----------------------------------------------------------------------------------------- */

#define CORE  0x0607AFu
#define ABORT 0x0607B0u
#define PMAP  100000u

enum { CREATE_LINK = 10, WRITE, READ, READSTB, TRIGGER, CLEAR, REMOTE, LOCAL, LOCK, UNLOCK, ENABLE_SRQ,
       DOCMD = 22, DESTROY_LINK, CREATE_INTR_CHAN = 25, DESTROY_INTR_CHAN };

static uint8_t  s_req[8192], s_rep[4096];
static uint32_t s_xid = 100;

static xdr_out_t call(uint32_t prog, uint32_t vers, uint32_t proc)
{
	xdr_out_t o = { .p = s_req, .max = sizeof(s_req) };
	xdr_put_u32(&o, 0); /* record mark */
	xdr_put_u32(&o, ++s_xid);
	xdr_put_u32(&o, 0); /* CALL */
	xdr_put_u32(&o, 2);
	xdr_put_u32(&o, prog);
	xdr_put_u32(&o, vers);
	xdr_put_u32(&o, proc);
	for (int i = 0; i < 4; i++) /* AUTH_NONE credential and verifier */
		xdr_put_u32(&o, 0);
	return o;
}

/* the xid of each connection's outstanding call */
static struct { vxi_conn_t *c; uint32_t xid; } s_sent[VXI_MAX_CONNS];

static void sent(vxi_conn_t *c, uint32_t xid)
{
	for (int i = 0; i < VXI_MAX_CONNS; i++)
		if ((s_sent[i].c == c) || !s_sent[i].c || (i == VXI_MAX_CONNS - 1)) {
			s_sent[i].c = c;
			s_sent[i].xid = xid;
			return;
		}
}

static uint32_t sent_xid(vxi_conn_t *c)
{
	for (int i = 0; i < VXI_MAX_CONNS; i++)
		if (s_sent[i].c == c)
			return s_sent[i].xid;
	return 0;
}

static void spin(int n)
{
	for (int i = 0; i < n; i++) {
		vxi_task();
		gpib_task();
	}
}

/* sends the record, in chunks of `chunk` bytes (0: all at once) */
static void send_chunked(vxi_conn_t *c, xdr_out_t *o, uint32_t chunk)
{
	uint32_t n = o->len - 4;
	s_req[0] = (uint8_t)(0x80 | (n >> 24));
	s_req[1] = (uint8_t)(n >> 16);
	s_req[2] = (uint8_t)(n >> 8);
	s_req[3] = (uint8_t)n;
	sent(c, ((uint32_t)s_req[4] << 24) | ((uint32_t)s_req[5] << 16) | ((uint32_t)s_req[6] << 8) | s_req[7]);
	for (uint32_t pos = 0; pos < o->len;) {
		uint32_t len = (chunk && (o->len - pos > chunk)) ? chunk : o->len - pos;
		uint32_t used = vxi_rx(c, &s_req[pos], len);
		assert(used == len);
		pos += used;
	}
}

static void send(vxi_conn_t *c, xdr_out_t *o)
{
	send_chunked(c, o, 0);
}

static bool reply_ready(vxi_conn_t *c)
{
	uint32_t n;
	return vxi_tx(c, &n) != NULL;
}

/* waits for the reply to the last call, checks its header; returns the results with the accept status in *stat */
static xdr_in_t reply_stat(vxi_conn_t *c, uint32_t *stat)
{
	uint32_t n = 0, got = 0;
	for (int i = 0; (i < 5000000) && !reply_ready(c); i++)
		spin(1);
	const uint8_t *p = vxi_tx(c, &n);
	assert(p && n <= sizeof(s_rep));
	while (p) { /* take it in two pieces, like a short send */
		uint32_t take = (n > 16) ? n / 2 : n;
		memcpy(&s_rep[got], p, take);
		got += take;
		vxi_tx_done(c, take);
		p = vxi_tx(c, &n);
	}
	xdr_in_t in = { .p = s_rep, .len = got };
	uint32_t mark = xdr_u32(&in);
	assert(mark == (0x80000000u | (got - 4)));
	assert(xdr_u32(&in) == sent_xid(c));
	assert(xdr_u32(&in) == 1); /* REPLY */
	assert(xdr_u32(&in) == 0); /* MSG_ACCEPTED */
	assert(xdr_u32(&in) == 0 && xdr_u32(&in) == 0);
	*stat = xdr_u32(&in);
	return in;
}

static xdr_in_t reply(vxi_conn_t *c)
{
	uint32_t stat;
	xdr_in_t in = reply_stat(c, &stat);
	assert(stat == 0);
	return in;
}

static void send_create_link(vxi_conn_t *c, const char *dev, bool lock, uint32_t lock_tmo)
{
	xdr_out_t o = call(CORE, 1, CREATE_LINK);
	xdr_put_u32(&o, 1234);
	xdr_put_u32(&o, lock);
	xdr_put_u32(&o, lock_tmo);
	xdr_put_opaque(&o, dev, (uint32_t)strlen(dev));
	send(c, &o);
}

static uint32_t create_link_reply(vxi_conn_t *c, uint32_t *err)
{
	xdr_in_t in = reply(c);
	*err = xdr_u32(&in);
	uint32_t lid = xdr_u32(&in);
	assert(xdr_u32(&in) == VXI_ABORT_PORT);
	assert(xdr_u32(&in) == VXI_MAX_DATA);
	assert(!in.err && in.pos == in.len);
	assert(*err || lid);
	return lid;
}

static uint32_t create_link(vxi_conn_t *c, const char *dev, bool lock, uint32_t *err)
{
	send_create_link(c, dev, lock, 0);
	return create_link_reply(c, err);
}

static uint32_t link_ok(vxi_conn_t *c, const char *dev)
{
	uint32_t err;
	uint32_t lid = create_link(c, dev, false, &err);
	assert(err == 0 && lid);
	return lid;
}

static void send_write(vxi_conn_t *c, uint32_t lid, const char *s, uint32_t flags, uint32_t lock_tmo)
{
	xdr_out_t o = call(CORE, 1, WRITE);
	xdr_put_u32(&o, lid);
	xdr_put_u32(&o, 2000);
	xdr_put_u32(&o, lock_tmo);
	xdr_put_u32(&o, flags);
	xdr_put_opaque(&o, s, (uint32_t)strlen(s));
	send(c, &o);
}

static uint32_t write_flags(vxi_conn_t *c, uint32_t lid, const char *s, uint32_t flags)
{
	send_write(c, lid, s, flags, 0);
	xdr_in_t in = reply(c);
	uint32_t err = xdr_u32(&in);
	uint32_t size = xdr_u32(&in);
	assert(err || (size == strlen(s)));
	return err;
}

static uint32_t write_end(vxi_conn_t *c, uint32_t lid, const char *s)
{
	return write_flags(c, lid, s, 8);
}

static void send_read(vxi_conn_t *c, uint32_t lid, uint32_t size, uint32_t io_tmo, int term)
{
	xdr_out_t o = call(CORE, 1, READ);
	xdr_put_u32(&o, lid);
	xdr_put_u32(&o, size);
	xdr_put_u32(&o, io_tmo);
	xdr_put_u32(&o, 0);
	xdr_put_u32(&o, (term >= 0) ? 0x80 : 0);
	xdr_put_u32(&o, (term >= 0) ? (uint32_t)term : 0);
	send(c, &o);
}

/* returns the error; data (NUL-terminated) and reason out */
static uint32_t read_reply(vxi_conn_t *c, char *data, uint32_t *reason)
{
	xdr_in_t in = reply(c);
	uint32_t err = xdr_u32(&in), n;
	*reason = xdr_u32(&in);
	const uint8_t *p = xdr_opaque(&in, &n, 4096);
	assert(!in.err && in.pos == in.len);
	memcpy(data, p, n);
	data[n] = '\0';
	return err;
}

static uint32_t generic(vxi_conn_t *c, uint32_t proc, uint32_t lid, uint32_t *extra)
{
	xdr_out_t o = call(CORE, 1, proc);
	xdr_put_u32(&o, lid);
	xdr_put_u32(&o, 0);
	xdr_put_u32(&o, 0);
	xdr_put_u32(&o, 2000);
	send(c, &o);
	xdr_in_t in = reply(c);
	uint32_t err = xdr_u32(&in);
	if (extra)
		*extra = xdr_u32(&in);
	assert(!in.err && in.pos == in.len);
	return err;
}

static uint32_t simple(vxi_conn_t *c, uint32_t proc, uint32_t lid)
{
	xdr_out_t o = call(CORE, 1, proc);
	xdr_put_u32(&o, lid);
	send(c, &o);
	xdr_in_t in = reply(c);
	return xdr_u32(&in);
}

static uint32_t lock(vxi_conn_t *c, uint32_t lid, uint32_t flags, uint32_t lock_tmo)
{
	xdr_out_t o = call(CORE, 1, LOCK);
	xdr_put_u32(&o, lid);
	xdr_put_u32(&o, flags);
	xdr_put_u32(&o, lock_tmo);
	send(c, &o);
	xdr_in_t in = reply(c);
	return xdr_u32(&in);
}

static uint8_t  s_dout[256];
static uint32_t s_dout_len;

static void send_docmd(vxi_conn_t *c, uint32_t lid, uint32_t cmd, bool norder, uint32_t dsize, const void *data,
                       uint32_t len)
{
	xdr_out_t o = call(CORE, 1, DOCMD);
	xdr_put_u32(&o, lid);
	xdr_put_u32(&o, 0);    /* flags */
	xdr_put_u32(&o, 2000); /* io_timeout */
	xdr_put_u32(&o, 0);    /* lock_timeout */
	xdr_put_u32(&o, cmd);
	xdr_put_u32(&o, norder);
	xdr_put_u32(&o, dsize);
	xdr_put_opaque(&o, data, len);
	send(c, &o);
}

/* returns the error; data_out in s_dout */
static uint32_t docmd(vxi_conn_t *c, uint32_t lid, uint32_t cmd, bool norder, uint32_t dsize, const void *data,
                      uint32_t len)
{
	send_docmd(c, lid, cmd, norder, dsize, data, len);
	xdr_in_t in = reply(c);
	uint32_t err = xdr_u32(&in);
	const uint8_t *p = xdr_opaque(&in, &s_dout_len, sizeof(s_dout));
	assert(!in.err && in.pos == in.len && (!err || !s_dout_len));
	memcpy(s_dout, p, s_dout_len);
	return err;
}

/* GPIB commands from an interface link; data_out repeats them */
static uint32_t gpib_cmds(vxi_conn_t *c, uint32_t lid, const char *b)
{
	uint32_t n = (uint32_t)strlen(b), err = docmd(c, lid, 0x020000, true, 1, b, n);
	assert(err || ((s_dout_len == n) && !memcmp(s_dout, b, n)));
	return err;
}

static uint32_t bus_status(vxi_conn_t *c, uint32_t lid, uint8_t which)
{
	uint8_t in[2] = { which, 0 }; /* little-endian: network_order false */
	assert(docmd(c, lid, 0x020001, false, 2, in, 2) == 0 && s_dout_len == 2);
	return s_dout[0] | ((uint32_t)s_dout[1] << 8);
}

static bool dev_got(const sim_dev_t *d, const char *s)
{
	bool ok = (d->in_len == strlen(s)) && !memcmp(d->in, s, d->in_len);
	if (!ok)
		fprintf(stderr, "instrument got: \"%.*s\", expected \"%s\"\n", d->in_len, d->in, s);
	return ok;
}

static void answer_idn(sim_dev_t *d)
{
	sim_answer(d, "ACME,M1,42,1.0\n", true);
}

static void setup(void)
{
	memset(s_sent, 0, sizeof(s_sent));
	memset(&s_intr, 0, sizeof(s_intr));
	sim_reset();
	gpib_init();
	vxi_init();
}

/* --- tests -------------------------------------------------------------------------------------------- */

static void test_portmap(void)
{
	setup();
	vxi_conn_t *c = vxi_open(VXI_CH_PORTMAP);
	uint32_t progs[] = { CORE, ABORT, 0x0607B1u }, ports[] = { VXI_CORE_PORT, VXI_ABORT_PORT, 0 };
	for (int i = 0; i < 3; i++) {
		xdr_out_t o = call(PMAP, 2, 3);
		xdr_put_u32(&o, progs[i]);
		xdr_put_u32(&o, 1);
		xdr_put_u32(&o, 6);
		xdr_put_u32(&o, 0);
		send(c, &o);
		xdr_in_t in = reply(c);
		assert(xdr_u32(&in) == ports[i] && in.pos == in.len);
	}
	xdr_out_t o = call(PMAP, 2, 0); /* NULL */
	send(c, &o);
	xdr_in_t in = reply(c);
	assert(in.pos == in.len);

	uint32_t stat;
	o = call(PMAP, 3, 3); /* wrong version */
	send(c, &o);
	in = reply_stat(c, &stat);
	assert(stat == 2 && xdr_u32(&in) == 2 && xdr_u32(&in) == 2);
	o = call(CORE, 1, CREATE_LINK); /* wrong program for this port */
	send(c, &o);
	reply_stat(c, &stat);
	assert(stat == 1);
	o = call(PMAP, 2, 5); /* CALLIT: not served */
	send(c, &o);
	reply_stat(c, &stat);
	assert(stat == 3);

	o = call(PMAP, 2, 3); /* the portmapper's own port */
	xdr_put_u32(&o, PMAP);
	xdr_put_u32(&o, 2);
	xdr_put_u32(&o, 17);
	xdr_put_u32(&o, 0);
	send(c, &o);
	in = reply(c);
	assert(xdr_u32(&in) == 111);

	o = call(PMAP, 2, 4); /* DUMP: four entries */
	send(c, &o);
	in = reply(c);
	int entries = 0;
	while (xdr_u32(&in) == 1) {
		uint32_t prog = xdr_u32(&in), vers = xdr_u32(&in), prot = xdr_u32(&in), port = xdr_u32(&in);
		assert((prog != CORE) || ((vers == 1) && (prot == 6) && (port == VXI_CORE_PORT)));
		entries++;
	}
	assert(entries == 4 && !in.err && in.pos == in.len);
	vxi_close(c);
}

static void test_portmap_udp(void)
{
	setup();
	xdr_out_t o = call(PMAP, 2, 3);
	xdr_put_u32(&o, CORE);
	xdr_put_u32(&o, 1);
	xdr_put_u32(&o, 6);
	xdr_put_u32(&o, 0);
	uint32_t n = vxi_udp(&s_req[4], o.len - 4, s_rep, sizeof(s_rep));
	xdr_in_t in = { .p = s_rep, .len = n };
	assert(xdr_u32(&in) == s_xid && xdr_u32(&in) == 1 && xdr_u32(&in) == 0);
	xdr_u32(&in);
	xdr_u32(&in);
	assert(xdr_u32(&in) == 0 && xdr_u32(&in) == VXI_CORE_PORT && in.pos == in.len);

	o = call(CORE, 1, 3);
	n = vxi_udp(&s_req[4], o.len - 4, s_rep, sizeof(s_rep));
	in = (xdr_in_t){ .p = s_rep, .len = n };
	for (int i = 0; i < 5; i++)
		xdr_u32(&in);
	assert(xdr_u32(&in) == 1); /* PROG_UNAVAIL */
	assert(vxi_udp(s_req, 7, s_rep, sizeof(s_rep)) == 0);
}

static void test_write_read(void)
{
	setup();
	sim_dev_t *d = sim_add(5, -1);
	d->on_message = answer_idn;
	vxi_conn_t *c = vxi_open(VXI_CH_CORE);
	uint32_t lid = link_ok(c, "inst0");

	assert(write_end(c, lid, "*IDN?\n") == 0);
	assert(dev_got(d, "*IDN?\n") && d->in_eoi[5] && d->messages == 1);

	char data[2048];
	uint32_t reason;
	send_read(c, lid, 1024, 2000, -1);
	assert(read_reply(c, data, &reason) == 0);
	assert(!strcmp(data, "ACME,M1,42,1.0\n") && reason == 4);

	/* term character, no EOI */
	sim_answer(d, "1.23\nXYZ", false);
	send_read(c, lid, 1024, 2000, '\n');
	assert(read_reply(c, data, &reason) == 0 && !strcmp(data, "1.23\n") && reason == 2);

	/* request count: the rest comes with the next read */
	sim_answer(d, "ABCDEFGH", true);
	send_read(c, lid, 4, 2000, -1);
	assert(read_reply(c, data, &reason) == 0 && !strcmp(data, "ABCD") && reason == 1);
	send_read(c, lid, 100, 2000, -1);
	assert(read_reply(c, data, &reason) == 0 && !strcmp(data, "EFGH") && reason == 4);

	/* split write: EOI only on the last byte */
	d->in_len = 0;
	d->messages = 0;
	assert(write_flags(c, lid, "AB", 0) == 0);
	assert(write_end(c, lid, "CD\n") == 0);
	assert(dev_got(d, "ABCD\n") && !d->in_eoi[1] && d->in_eoi[4] && d->messages == 1);

	/* nothing to write: no bus action */
	uint16_t ncmds = d->ncmds;
	assert(write_end(c, lid, "") == 0 && d->ncmds == ncmds && dev_got(d, "ABCD\n"));

	/* more than maxRecvSize: error 5, nothing sent, the connection lives on (1500 B fits rx, 5000 B doesn't) */
	static char big[5001];
	uint32_t sizes[] = { 1025, 1500, 5000 };
	for (int i = 0; i < 3; i++) {
		memset(big, 'x', sizes[i]);
		big[sizes[i]] = '\0';
		send_write(c, lid, big, 8, 0);
		xdr_in_t in = reply(c);
		assert(xdr_u32(&in) == 5 && xdr_u32(&in) == 0 && !vxi_failed(c));
		send_write(c, 999, big, 8, 0);
		in = reply(c);
		assert(xdr_u32(&in) == 4 && !vxi_failed(c));
	}
	assert(dev_got(d, "ABCD\n"));
	assert(write_end(c, lid, "E\n") == 0 && dev_got(d, "ABCD\nE\n"));

	assert(simple(c, DESTROY_LINK, lid) == 0);
	assert(simple(c, DESTROY_LINK, lid) == 4);
	vxi_close(c);
}

static void test_byte_by_byte_and_fragments(void)
{
	setup();
	sim_dev_t *d = sim_add(5, -1);
	vxi_conn_t *c = vxi_open(VXI_CH_CORE);
	uint32_t lid = link_ok(c, "inst0");

	xdr_out_t o = call(CORE, 1, WRITE);
	xdr_put_u32(&o, lid);
	xdr_put_u32(&o, 2000);
	xdr_put_u32(&o, 0);
	xdr_put_u32(&o, 8);
	xdr_put_opaque(&o, "HELLO\n", 6);
	send_chunked(c, &o, 1);
	xdr_in_t in = reply(c);
	assert(xdr_u32(&in) == 0 && xdr_u32(&in) == 6 && dev_got(d, "HELLO\n"));

	/* the same call as two fragments */
	d->in_len = 0;
	o = call(CORE, 1, WRITE);
	xdr_put_u32(&o, lid);
	xdr_put_u32(&o, 2000);
	xdr_put_u32(&o, 0);
	xdr_put_u32(&o, 8);
	xdr_put_opaque(&o, "XY\n", 3);
	uint8_t rec[256];
	uint32_t body = o.len - 4, first = 12;
	uint32_t m1 = first, m2 = 0x80000000u | (body - first);
	uint8_t marks[8] = { (uint8_t)(m1 >> 24), (uint8_t)(m1 >> 16), (uint8_t)(m1 >> 8), (uint8_t)m1,
	                     (uint8_t)(m2 >> 24), (uint8_t)(m2 >> 16), (uint8_t)(m2 >> 8), (uint8_t)m2 };
	memcpy(rec, marks, 4);
	memcpy(&rec[4], &s_req[4], first);
	memcpy(&rec[4 + first], &marks[4], 4);
	memcpy(&rec[8 + first], &s_req[4 + first], body - first);
	sent(c, s_xid);
	assert(vxi_rx(c, rec, body + 8) == body + 8);
	in = reply(c);
	assert(xdr_u32(&in) == 0 && dev_got(d, "XY\n"));
	vxi_close(c);
}

static void test_addresses(void)
{
	setup();
	sim_dev_t *a = sim_add(7, -1), *b = sim_add(9, 2);
	vxi_conn_t *c = vxi_open(VXI_CH_CORE);
	uint32_t err;

	uint32_t l1 = link_ok(c, "gpib0,7");
	uint32_t l2 = link_ok(c, "GPIB0,9,98");
	assert(write_end(c, l1, "A\n") == 0 && dev_got(a, "A\n"));
	assert(write_end(c, l2, "B\n") == 0 && dev_got(b, "B\n"));
	assert(simple(c, DESTROY_LINK, l2) == 0);
	l2 = link_ok(c, "hpib,9,2");
	assert(write_end(c, l2, "C\n") == 0 && dev_got(b, "B\nC\n"));
	assert(simple(c, DESTROY_LINK, l2) == 0);

	/* other interface names: inst0,PAD (R&S VISA), hpib7, and one set with 'net vxi' */
	const char *names[] = { "inst0,9,2", "HPIB7,9,2", "Ext1,9,2" };
	strcpy(settings.vxi_intf, "eXT1");
	for (int i = 0; i < 3; i++) {
		l2 = link_ok(c, names[i]);
		b->in_len = 0;
		assert(write_end(c, l2, "D\n") == 0 && dev_got(b, "D\n"));
		assert(simple(c, DESTROY_LINK, l2) == 0);
	}
	assert(create_link(c, "ext,9", false, &err) == 0 && err == 3);
	assert(create_link(c, "ext12,9", false, &err) == 0 && err == 3);
	assert(simple(c, DESTROY_LINK, link_ok(c, "ext1")) == 0); /* an interface link */
	memset(settings.vxi_intf, 0, sizeof(settings.vxi_intf));
	assert(create_link(c, "ext1", false, &err) == 0 && err == 3);
	assert(create_link(c, "ext1,9", false, &err) == 0 && err == 3);
	l2 = link_ok(c, "gpib0,9,2");

	const char *bad[] = { "inst1", "gpib1", "gpib0,", "gpib1,5", "gpib0,7x", "com1", "", "inst0,",
	                      "inst00,5", ",5",
	                      "gpib0,1234567890123456789012345678901234567890123456789012345678901234567890" };
	for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		assert(create_link(c, bad[i], false, &err) == 0 && err == 3);
	}
	const char *invalid[] = { "gpib0,31", "gpib0,7,31", "gpib0,7,127" }; /* no such GPIB address */
	for (unsigned i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
		assert(create_link(c, invalid[i], false, &err) == 0 && err == 21);
	}
	assert(simple(c, DESTROY_LINK, link_ok(c, "gpib0,7,30")) == 0);
	link_ok(c, "gpib00,7,96"); /* interface 0 written "00", SAD 0 written 96 */
	assert(write_end(c, 999, "X") == 4);

	/* links run out: at least 14 (VXI-11.2 B.4) */
	for (int i = 3; i < VXI_MAX_LINKS; i++)
		link_ok(c, "inst0");
	assert(VXI_MAX_LINKS >= 14);
	assert(create_link(c, "inst0", false, &err) == 0 && err == 9);

	/* another connection can't use this one's links */
	vxi_conn_t *c2 = vxi_open(VXI_CH_CORE);
	assert(write_end(c2, l1, "X") == 4);
	vxi_close(c2);
	vxi_close(c);

	/* closing freed them */
	c = vxi_open(VXI_CH_CORE);
	link_ok(c, "inst0");
	vxi_close(c);
}

static void test_control(void)
{
	setup();
	sim_dev_t *d = sim_add(5, -1);
	vxi_conn_t *c = vxi_open(VXI_CH_CORE);
	uint32_t lid = link_ok(c, "inst0"), stb;

	d->status = 0x42;
	d->srq = true;
	assert(generic(c, READSTB, lid, &stb) == 0 && stb == 0x42);
	d->ncmds = 0;
	assert(generic(c, TRIGGER, lid, NULL) == 0 && d->get == 1);
	assert(d->ncmds == 5 && d->cmds[0] == 0x40 && d->cmds[1] == 0x3F && d->cmds[2] == 0x25 && d->cmds[3] == 0x08);
	assert(generic(c, CLEAR, lid, NULL) == 0 && d->sdc == 1);
	assert(generic(c, LOCAL, lid, NULL) == 0 && d->gtl == 1);
	d->ncmds = 0;
	assert(generic(c, REMOTE, lid, NULL) == 0 && d->llo == 1); /* SET RWLS: LLO while listen-addressed */
	assert(d->ncmds == 5 && d->cmds[0] == 0x40 && d->cmds[1] == 0x3F && d->cmds[2] == 0x25 && d->cmds[3] == 0x11);

	uint16_t n0 = d->ncmds;
	assert(docmd(c, lid, 0x020010, true, 0, "", 0) == 8 && d->ncmds == n0); /* a device link (VXI-11.2 B.5.2) */
	assert(docmd(c, 999, 0x020010, true, 0, "", 0) == 4);
	xdr_out_t o = call(CORE, 1, DOCMD);
	xdr_put_u32(&o, lid);
	send(c, &o);
	uint32_t stat;
	reply_stat(c, &stat);
	assert(stat == 4); /* GARBAGE_ARGS */
	o = call(CORE, 1, DESTROY_INTR_CHAN);
	send(c, &o);
	xdr_in_t in = reply(c);
	assert(xdr_u32(&in) == 6 && in.pos == in.len);
	o = call(CORE, 1, 0); /* NULL */
	send(c, &o);
	in = reply(c);
	assert(in.pos == in.len);
	o = call(CORE, 1, 99);
	send(c, &o);
	reply_stat(c, &stat);
	assert(stat == 3);
	o = call(CORE, 1, WRITE); /* no arguments */
	send(c, &o);
	reply_stat(c, &stat);
	assert(stat == 4);
	vxi_close(c);
}

static void test_locks(void)
{
	setup();
	sim_dev_t *d = sim_add(5, -1);
	vxi_conn_t *a = vxi_open(VXI_CH_CORE), *b = vxi_open(VXI_CH_CORE);
	uint32_t la = link_ok(a, "inst0"), lb = link_ok(b, "gpib0,5"), err;

	assert(simple(a, UNLOCK, la) == 12);
	assert(lock(a, la, 0, 0) == 0);
	assert(lock(a, la, 0, 0) == 11); /* this link has it already (B.6.72) */
	assert(lock(b, lb, 0, 0) == 11);
	assert(write_end(b, lb, "X\n") == 11);
	assert(create_link(b, "inst0", true, &err) == 0 && err == 11);
	assert(write_end(a, la, "A\n") == 0 && dev_got(d, "A\n"));

	/* waitlock: times out while the lock is held */
	uint32_t t0 = board_millis();
	send_write(b, lb, "B\n", 9, 50);
	xdr_in_t in = reply(b);
	assert(xdr_u32(&in) == 11 && (board_millis() - t0) >= 50);

	/* waitlock: proceeds once it's released */
	send_write(b, lb, "B\n", 9, 10000);
	spin(1000);
	assert(!reply_ready(b));
	assert(simple(a, UNLOCK, la) == 0);
	in = reply(b);
	assert(xdr_u32(&in) == 0 && dev_got(d, "A\nB\n"));

	/* the time spent waiting for the lock doesn't count against io_timeout (2 s here) */
	assert(lock(a, la, 0, 0) == 0);
	send_write(b, lb, "C\n", 9, 100000);
	spin(100);
	sim_now_us += 5000000;
	spin(100);
	assert(!reply_ready(b));
	assert(simple(a, UNLOCK, la) == 0);
	in = reply(b);
	assert(xdr_u32(&in) == 0 && dev_got(d, "A\nB\nC\n"));

	/* create_link with lockDevice waits up to lock_timeout for the lock */
	assert(lock(a, la, 0, 0) == 0);
	t0 = board_millis();
	send_create_link(b, "inst0", true, 50);
	assert(create_link_reply(b, &err) == 0 && err == 11 && (board_millis() - t0) >= 50);
	send_create_link(b, "inst0", true, 100000);
	spin(1000);
	assert(!reply_ready(b));
	assert(simple(a, UNLOCK, la) == 0);
	uint32_t lc = create_link_reply(b, &err);
	assert(err == 0 && lc);
	assert(lock(a, la, 0, 0) == 11); /* b's new link holds it */
	assert(simple(b, UNLOCK, lc) == 0);
	assert(simple(b, DESTROY_LINK, lc) == 0);

	/* a lock dies with its link */
	assert(lock(a, la, 0, 0) == 0);
	assert(simple(a, DESTROY_LINK, la) == 0);
	assert(lock(b, lb, 0, 0) == 0);
	vxi_close(a);
	vxi_close(b);
}

static void test_timeout_and_abort(void)
{
	setup();
	sim_add(5, -1); /* never talks */
	vxi_conn_t *c = vxi_open(VXI_CH_CORE), *ab = vxi_open(VXI_CH_ABORT);
	uint32_t lid = link_ok(c, "inst0"), reason;
	char data[64];

	send_read(c, lid, 100, 50, -1);
	assert(read_reply(c, data, &reason) == 15 && !data[0]);

	/* io_timeout past 65.535 s (the bus job's old 16-bit limit) */
	uint32_t t0 = board_millis();
	send_read(c, lid, 100, 70000, -1);
	spin(100);
	sim_now_us += 66000000;
	spin(100);
	assert(!reply_ready(c));
	sim_now_us += 5000000;
	assert(read_reply(c, data, &reason) == 15 && (board_millis() - t0) >= 70000);

	/* an infinite io_timeout (pyvisa-py's timeout=None) ends after 120 s, as on the E5810 */
	t0 = board_millis();
	send_read(c, lid, 100, 0xFFFFFFFFu, -1);
	spin(100);
	sim_now_us += 110000000;
	spin(100);
	assert(!reply_ready(c));
	sim_now_us += 11000000;
	assert(read_reply(c, data, &reason) == 15 && (board_millis() - t0) >= 120000);

	send_read(c, lid, 100, 100000, -1);
	spin(2000);
	assert(!reply_ready(c));
	xdr_out_t o = call(ABORT, 1, 1);
	xdr_put_u32(&o, lid);
	send(ab, &o);
	xdr_in_t in = reply(ab);
	assert(xdr_u32(&in) == 0);
	assert(read_reply(c, data, &reason) == 23);

	o = call(ABORT, 1, 1);
	xdr_put_u32(&o, 999);
	send(ab, &o);
	in = reply(ab);
	assert(xdr_u32(&in) == 4);

	/* a job running when its connection closes: aborted, the bus is free again */
	send_read(c, lid, 100, 100000, -1);
	spin(2000);
	vxi_close(c);
	spin(100);
	c = vxi_open(VXI_CH_CORE);
	lid = link_ok(c, "inst0");
	send_read(c, lid, 100, 20, -1);
	assert(read_reply(c, data, &reason) == 15);
	vxi_close(c);
	vxi_close(ab);
}

static uint32_t device_abort(vxi_conn_t *ab, uint32_t lid)
{
	xdr_out_t o = call(ABORT, 1, 1);
	xdr_put_u32(&o, lid);
	send(ab, &o);
	xdr_in_t in = reply(ab);
	return xdr_u32(&in);
}

static vxi_conn_t *open_from(vxi_channel_t ch, uint32_t ip)
{
	vxi_conn_t *c = vxi_open(ch);
	assert(c);
	vxi_set_peer(c, ip);
	return c;
}

/* the abort channel is released with its core connection (VXI-11 B.4.5) */
static void test_abort_channel_closes(void)
{
	enum { PC1 = 0x0A000001, PC2 = 0x0A000002 };
	setup();
	sim_add(5, -1);

	/* never used: the client's only core connection; another client's, and one without a link yet, don't count */
	vxi_conn_t *other = open_from(VXI_CH_CORE, PC2), *a = open_from(VXI_CH_CORE, PC1), *b = open_from(VXI_CH_CORE, PC1);
	uint32_t lo = link_ok(other, "inst0"), la = link_ok(a, "inst0");
	vxi_conn_t *ab = open_from(VXI_CH_ABORT, PC1);
	vxi_close(other);
	assert(!vxi_failed(ab));
	vxi_close(a);
	assert(vxi_failed(ab));
	vxi_close(ab);

	/* two core connections of one client: unused, it stays until both are gone (it may be either's) */
	a = open_from(VXI_CH_CORE, PC1);
	la = link_ok(a, "inst0");
	uint32_t lb = link_ok(b, "inst0");
	ab = open_from(VXI_CH_ABORT, PC1);
	vxi_close(a);
	assert(!vxi_failed(ab) && device_abort(ab, la) == 4 && device_abort(ab, lb) == 0);
	vxi_close(b);
	assert(vxi_failed(ab));
	vxi_close(ab);

	/* device_abort shows whose it is: closed with that one, kept when the other goes */
	a = open_from(VXI_CH_CORE, PC1);
	b = open_from(VXI_CH_CORE, PC1);
	la = link_ok(a, "inst0");
	lb = link_ok(b, "inst0");
	ab = open_from(VXI_CH_ABORT, PC1);
	vxi_conn_t *bb = open_from(VXI_CH_ABORT, PC1);
	assert(device_abort(ab, la) == 0 && device_abort(bb, lb) == 0);
	vxi_close(a);
	assert(vxi_failed(ab) && !vxi_failed(bb));
	vxi_close(ab);

	/* one that served both stays for the one left; a new connection in the old one's slot is not it */
	a = open_from(VXI_CH_CORE, PC1);
	la = link_ok(a, "inst0");
	assert(device_abort(bb, la) == 0);
	vxi_close(b);
	assert(!vxi_failed(bb));
	b = open_from(VXI_CH_CORE, PC1);
	vxi_close(b);
	assert(!vxi_failed(bb));
	vxi_close(a);
	assert(vxi_failed(bb));
	vxi_close(bb);

	/* no core connection to tie it to: left to the client */
	ab = open_from(VXI_CH_ABORT, PC1);
	assert(device_abort(ab, lo) == 4 && !vxi_failed(ab));
	vxi_close(ab);
}

static void test_bus_sharing(void)
{
	setup();
	sim_dev_t *a = sim_add(5, -1), *b = sim_add(6, -1);
	vxi_conn_t *ca = vxi_open(VXI_CH_CORE), *cb = vxi_open(VXI_CH_CORE);
	uint32_t la = link_ok(ca, "gpib0,5"), lb = link_ok(cb, "gpib0,6");

	/* A leaves its message open: B's call runs, and A goes on where it was (VXI-11 B.2.4: calls are serialised) */
	assert(write_flags(ca, la, "AB", 0) == 0);
	assert(write_end(cb, lb, "X\n") == 0 && dev_got(b, "X\n"));
	assert(write_end(ca, la, "C\n") == 0 && dev_got(a, "ABC\n") && dev_got(b, "X\n"));

	/* another front end waits for an open message; a holder that disconnects is unaddressed, and it goes on */
	assert(write_flags(ca, la, "DE", 0) == 0);
	gpib_job_t tw = { .op = GPIB_OP_WRITE, .addr = 6, .flags = GPIB_EOI | GPIB_END, .buf = (uint8_t *)(uintptr_t)"Y\n",
	                  .len = 2, .timeout_ms = 1000 };
	assert(gpib_submit(&tw, GPIB_OWNER_TMC));
	spin(20000);
	assert(tw.status == GPIB_PENDING);
	vxi_close(ca);
	spin(20000);
	assert(tw.status == GPIB_OK && dev_got(b, "X\nY\n"));
	assert(!gpib_holds_bus(GPIB_OWNER_VXI));
	vxi_close(cb);
}

/* VXI-11 listens from power-on: until the instrument search ends, calls wait and nothing reaches the bus */
static void test_hold(void)
{
	setup();
	sim_dev_t *d = sim_add(6, -1);
	vxi_hold_bus(true);
	vxi_conn_t *c = vxi_open(VXI_CH_CORE);
	uint32_t err, lid = link_ok(c, "gpib0,6"), stb;
	assert(create_link(c, "inst0", false, &err) == 0 && err == 3);

	send_write(c, lid, "A\n", 8, 0);
	spin(20000);
	assert(!reply_ready(c) && d->in_len == 0 && d->ncmds == 0);
	vxi_hold_bus(false);
	xdr_in_t in = reply(c);
	assert(xdr_u32(&in) == 0 && dev_got(d, "A\n"));

	vxi_hold_bus(true); /* a serial poll waits too, and io_timeout still runs */
	xdr_out_t o = call(CORE, 1, READSTB);
	xdr_put_u32(&o, lid);
	xdr_put_u32(&o, 0);
	xdr_put_u32(&o, 0);
	xdr_put_u32(&o, 50);
	send(c, &o);
	in = reply(c);
	assert(xdr_u32(&in) == 15);
	vxi_hold_bus(false);
	assert(generic(c, READSTB, lid, &stb) == 0);
	vxi_close(c);
}

/* findings of the rule-by-rule check against VXI-11 (gpib-core/docs/vxi11-conformance.md) */
static void test_conformance(void)
{
	uint32_t err, reason, stb;
	char data[64];

	/* create_link whose lock wait times out creates no link (B.6.7) */
	setup();
	sim_dev_t *d = sim_add(5, -1);
	vxi_conn_t *a = vxi_open(VXI_CH_CORE), *b = vxi_open(VXI_CH_CORE);
	uint32_t la = link_ok(a, "gpib0,5"), lb;
	assert(lock(a, la, 0, 0) == 0);
	for (int i = 0; i < VXI_MAX_LINKS; i++) {
		send_create_link(b, "gpib0,5", true, 5);
		assert(create_link_reply(b, &err) == 0 && err == 11);
	}
	link_ok(b, "gpib0,5");

	/* an infinite lock_timeout waits (B.4.3) */
	lb = link_ok(b, "gpib0,5");
	xdr_out_t o = call(CORE, 1, LOCK);
	xdr_put_u32(&o, lb);
	xdr_put_u32(&o, 1);
	xdr_put_u32(&o, 0xFFFFFFFFu);
	send(b, &o);
	spin(1000);
	sim_now_us += 10000000;
	spin(100);
	assert(!reply_ready(b));
	assert(simple(a, UNLOCK, la) == 0);
	xdr_in_t in = reply(b);
	assert(xdr_u32(&in) == 0);
	assert(simple(b, UNLOCK, lb) == 0);

	/* a lock on a device whose message another link left open ends that message */
	assert(write_flags(a, la, "AB", 0) == 0);
	assert(lock(b, lb, 0, 0) == 0);
	assert(write_end(a, la, "C\n") == 11);
	assert(write_end(b, lb, "X\n") == 0);
	vxi_close(a);
	vxi_close(b);

	/* a serial poll mid-message, then destroy_link: the bus is free for the other front ends (B.6.9) */
	setup();
	d = sim_add(5, -1);
	vxi_conn_t *c = vxi_open(VXI_CH_CORE);
	uint32_t lid = link_ok(c, "gpib0,5");
	sim_answer(d, "0123456789\n", true);
	send_read(c, lid, 4, 2000, -1);
	assert(read_reply(c, data, &reason) == 0 && reason == 1 && gpib_holds_bus(GPIB_OWNER_VXI));
	assert(generic(c, READSTB, lid, &stb) == 0);
	assert(simple(c, DESTROY_LINK, lid) == 0);
	spin(1000);
	gpib_job_t j = { .op = GPIB_OP_WRITE, .addr = 5, .flags = GPIB_EOI | GPIB_END, .buf = (uint8_t *)(uintptr_t)"X\n",
	                 .len = 2, .timeout_ms = 1000 };
	assert(gpib_submit(&j, GPIB_OWNER_TMC));
	spin(20000);
	assert(!gpib_holds_bus(GPIB_OWNER_VXI) && (j.status == GPIB_OK));
	vxi_close(c);

	/* io_timeout holds while the job waits behind another front end's open message (B.6.19) */
	setup();
	d = sim_add(5, -1);
	j = (gpib_job_t){ .op = GPIB_OP_WRITE, .addr = 5, .buf = (uint8_t *)(uintptr_t)"AB", .len = 2, .timeout_ms = 1000 };
	assert(gpib_run(&j, GPIB_OWNER_TMC) == GPIB_OK);
	c = vxi_open(VXI_CH_CORE);
	lid = link_ok(c, "gpib0,5");
	send_write(c, lid, "X\n", 8, 0);
	spin(100);
	sim_now_us += 3000000;
	in = reply(c);
	assert(xdr_u32(&in) == 15);
	vxi_close(c);

	/* clear and local with short timeouts: their settling delays don't count (B.6.52, B.6.68) */
	setup();
	d = sim_add(5, -1);
	c = vxi_open(VXI_CH_CORE);
	lid = link_ok(c, "gpib0,5");
	uint32_t procs[] = { CLEAR, LOCAL }, tmos[] = { 100, 50 };
	for (int i = 0; i < 2; i++) {
		o = call(CORE, 1, procs[i]);
		xdr_put_u32(&o, lid);
		xdr_put_u32(&o, 0);
		xdr_put_u32(&o, 0);
		xdr_put_u32(&o, tmos[i]);
		send(c, &o);
		in = reply(c);
		assert(xdr_u32(&in) == 0);
	}
	assert(d->sdc == 1 && d->gtl == 1);

	/* a read of 0 bytes doesn't touch the bus (B.6.23) */
	uint16_t n0 = d->ncmds;
	send_read(c, lid, 0, 2000, -1);
	assert(read_reply(c, data, &reason) == 0 && reason == 1 && d->ncmds == n0 && !gpib_holds_bus(GPIB_OWNER_VXI));

	/* address 0 is the adapter's own */
	assert(create_link(c, "gpib0,0", false, &err) == 0 && err == 21);
	vxi_close(c);
}

/* links to the interface and device_docmd (VXI-11.2 B.1.3, B.4, B.5) */
static void test_interface(void)
{
	setup();
	sim_dev_t *a = sim_add(5, -1), *b = sim_add(6, -1);
	vxi_conn_t *c = vxi_open(VXI_CH_CORE), *c2 = vxi_open(VXI_CH_CORE);
	uint32_t err, reason, stb;
	char data[64];

	/* an interface name alone is a link to the interface (B.1.3) */
	const char *names[] = { "GPIB0", "gpib", "hpib7", "hpib" };
	for (int i = 0; i < 4; i++)
		assert(simple(c, DESTROY_LINK, link_ok(c, names[i])) == 0);
	uint32_t li = link_ok(c, "gpib0"), lb = link_ok(c2, "gpib0,6");

	/* refused without bus action: remote, local, readstb (B.4.10, B.4.12, B.4.17); other commands (B.5.1); sizes
	 * other than table B.1's, bus status other than 1-8, bus address over 30 (B.5.3, B.5.10) */
	assert(generic(c, REMOTE, li, NULL) == 8 && generic(c, LOCAL, li, NULL) == 8);
	assert(generic(c, READSTB, li, &stb) == 8);
	assert(docmd(c, li, 0x020005, true, 2, "\0\1", 2) == 8 && docmd(c, li, 0x030000, true, 1, "", 0) == 8);
	static const uint8_t zeros[200];
	uint32_t bad[][3] = { { 0x020000, 2, 1 }, { 0x020000, 1, 129 }, { 0x020001, 2, 4 }, { 0x020001, 4, 2 },
	                      { 0x020002, 1, 2 },  { 0x020003, 2, 1 },   { 0x020004, 4, 2 }, { 0x02000A, 2, 4 },
	                      { 0x020010, 1, 1 } };
	for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
		assert(docmd(c, li, bad[i][0], true, bad[i][1], zeros, bad[i][2]) == 5);
	assert(docmd(c, li, 0x020001, false, 2, "\x09\0", 2) == 5 && docmd(c, li, 0x020001, false, 2, "\0\0", 2) == 5);
	assert(docmd(c, li, 0x02000A, true, 4, "\0\0\0\x1F", 4) == 5);
	assert(a->ncmds == 0 && b->ncmds == 0);

	/* bus status (B.5.6, table B.2), in the client's byte order (VXI-11 B.6.99) */
	assert(bus_status(c, li, 1) == 1 && bus_status(c, li, 2) == 0 && bus_status(c, li, 3) == 0);
	assert(bus_status(c, li, 4) == 1 && bus_status(c, li, 5) == 1);
	assert(bus_status(c, li, 6) == 0 && bus_status(c, li, 7) == 0 && bus_status(c, li, 8) == 0);
	a->srq = true;
	spin(10);
	assert(docmd(c, li, 0x020001, true, 2, "\0\2", 2) == 0 && s_dout_len == 2 && s_dout[0] == 0 && s_dout[1] == 1);
	a->srq = false;

	/* send command (B.5.5), then SEND DATA BYTES with END as asked (B.4.2) */
	assert(gpib_cmds(c, li, "\x3F\x40\x25") == 0); /* UNL, MTA, LAD 5 */
	assert(bus_status(c, li, 6) == 1 && bus_status(c, li, 7) == 0 && bus_status(c, li, 3) == 1);
	assert(gpib_holds_bus(GPIB_OWNER_VXI));
	assert(write_end(c, li, "A\n") == 0 && write_flags(c, li, "B", 0) == 0);
	assert(dev_got(a, "A\nB") && a->in_eoi[1] && !a->in_eoi[2] && b->in_len == 0);

	/* the addressing holds the bus against other front ends, like an open message */
	gpib_job_t tw = { .op = GPIB_OP_WRITE, .addr = 6, .flags = GPIB_EOI | GPIB_END, .buf = (uint8_t *)(uintptr_t)"T\n",
	                  .len = 2, .timeout_ms = 1000 };
	assert(gpib_submit(&tw, GPIB_OWNER_TMC));
	spin(20000);
	assert(tw.status == GPIB_PENDING && b->in_len == 0);

	/* RECEIVE RESPONSE MESSAGE from the talker the interface addressed (B.4.4) */
	sim_answer(a, "42\n", true);
	assert(gpib_cmds(c, li, "\x3F\x20\x45") == 0); /* UNL, MLA, TAD 5 */
	assert(bus_status(c, li, 6) == 0 && bus_status(c, li, 7) == 1);
	send_read(c, li, 100, 2000, -1);
	assert(read_reply(c, data, &reason) == 0 && !strcmp(data, "42\n") && reason == 4);

	/* trigger: GET to the instruments addressed (B.4.8); clear: DCL to all (B.4.6) */
	assert(gpib_cmds(c, li, "\x5F\x3F\x25\x26") == 0);
	assert(generic(c, TRIGGER, li, NULL) == 0 && a->get == 1 && b->get == 1);
	assert(generic(c, CLEAR, li, NULL) == 0 && a->dcl == 1 && b->dcl == 1 && a->sdc == 0);

	/* unaddressing ends the hold: the other front end goes on */
	assert(gpib_holds_bus(GPIB_OWNER_VXI) && tw.status == GPIB_PENDING);
	assert(gpib_cmds(c, li, "\x3F\x5F") == 0 && !gpib_holds_bus(GPIB_OWNER_VXI));
	spin(20000);
	assert(tw.status == GPIB_OK && dev_got(b, "T\n"));

	/* other VXI-11 links aren't held off: they re-address the bus and end the hold (as on an E5810) */
	assert(gpib_cmds(c, li, "\x3F\x40\x25") == 0 && gpib_holds_bus(GPIB_OWNER_VXI));
	assert(gpib_submit(&tw, GPIB_OWNER_TMC));
	assert(write_end(c2, lb, "X\n") == 0 && !gpib_holds_bus(GPIB_OWNER_VXI));
	spin(20000);
	assert(tw.status == GPIB_OK && dev_got(b, "T\nX\nT\n"));

	/* a serial poll still runs, and ends the hold: it unaddresses */
	assert(gpib_cmds(c, li, "\x3F\x40\x25") == 0 && gpib_holds_bus(GPIB_OWNER_VXI));
	uint8_t sb = 0;
	gpib_job_t sp = { .op = GPIB_OP_SPOLL, .addr = 6, .buf = &sb, .timeout_ms = 1000 };
	assert(gpib_submit_priority(&sp));
	spin(20000);
	assert(sp.status == GPIB_OK && !gpib_holds_bus(GPIB_OWNER_VXI) && !a->listener);

	/* a bus scan as python-vxi11's find_listeners does it: address, ATN false, an addressed listener holds NDAC */
	for (uint8_t pad = 4; pad <= 7; pad++) {
		char scan[] = { 0x3F, 0x5F, 0x40, (char)(0x20 | pad), 0 };
		assert(gpib_cmds(c, li, scan) == 0 && docmd(c, li, 0x020002, true, 2, "\0\0", 2) == 0);
		spin(10);
		assert(bus_status(c, li, 3) == ((pad == 5) || (pad == 6)));
	}
	assert(gpib_cmds(c, li, "\x3F\x20\x45") == 0); /* a talker left addressed: another link still gets through */
	uint16_t na = a->in_len;
	assert(write_end(c2, link_ok(c2, "gpib0,5"), "Q\n") == 0 && (a->in_len == na + 2) && !gpib_holds_bus(GPIB_OWNER_VXI));

	/* REN control (B.5.8): off for later calls too, until device_remote */
	assert(docmd(c, li, 0x020003, true, 2, "\0\0", 2) == 0 && s_dout_len == 2 && bus_status(c, li, 1) == 0);
	uint32_t t0 = board_millis();
	assert(write_end(c2, lb, "Y\n") == 0 && !gpib_ren_asserted());
	assert(generic(c2, REMOTE, lb, NULL) == 0 && gpib_ren_asserted());
	assert((board_millis() - t0) >= 100); /* REN false 100 ms first (IEEE 488.2 16.2.11.1) */

	/* ATN control (B.5.7); IFC (B.5.11) ends the hold, no data_out; pass control: the adapter stays in charge */
	assert(docmd(c, li, 0x020002, true, 2, "\0\1", 2) == 0 && s_dout_len == 2 && s_dout[1] == 1);
	assert(!gpib_unplugged() && phy_atn_asserted()); /* the main loop's unplug check doesn't release it */
	int ifc = a->ifc;
	assert(gpib_cmds(c, li, "\x3F\x40\x25") == 0 && gpib_holds_bus(GPIB_OWNER_VXI));
	assert(docmd(c, li, 0x020010, false, 7, "", 0) == 0 && s_dout_len == 0 && a->ifc == ifc + 1);
	assert(!gpib_holds_bus(GPIB_OWNER_VXI) && bus_status(c, li, 6) == 0);
	assert(docmd(c, li, 0x020004, true, 4, "\0\0\0\5", 4) == 17);

	/* destroying the link mid-addressing unaddresses the bus before another front end's job runs */
	assert(gpib_cmds(c, li, "\x3F\x20\x45") == 0 && gpib_holds_bus(GPIB_OWNER_VXI)); /* instrument 5 talks */
	gpib_job_t clr = { .op = GPIB_OP_SDC, .addr = 6, .timeout_ms = 1000 };
	assert(gpib_submit(&clr, GPIB_OWNER_TMC));
	spin(1000);
	assert(clr.status == GPIB_PENDING);
	assert(simple(c, DESTROY_LINK, li) == 0);
	spin(20000);
	assert(clr.status == GPIB_OK && !a->talker && !gpib_holds_bus(GPIB_OWNER_VXI) && !gpib_holds_bus(GPIB_OWNER_TMC));

	/* bus address (B.5.10): used in the addressing; a link to it is refused */
	li = link_ok(c, "gpib0");
	assert(docmd(c, li, 0x02000A, true, 4, "\0\0\0\x15", 4) == 0 && bus_status(c, li, 8) == 21);
	assert(docmd(c, li, 0x02000A, false, 4, "\x15\0\0\0", 4) == 0 && bus_status(c, li, 8) == 21);
	assert(create_link(c2, "gpib0,21", false, &err) == 0 && err == 21);
	link_ok(c2, "gpib0,0"); /* 0 is free now */
	a->ncmds = 0;
	assert(write_end(c2, link_ok(c2, "gpib0,5"), "Z\n") == 0);
	assert(a->ncmds >= 4 && a->cmds[0] == 0x5F && a->cmds[1] == 0x55); /* UNT, MTA 21 */

	/* locks on interface links keep out other interface links only */
	uint32_t li2 = link_ok(c2, "gpib0");
	assert(lock(c, li, 0, 0) == 0 && lock(c2, li2, 0, 0) == 11 && lock(c2, lb, 0, 0) == 0);
	vxi_close(c);
	vxi_close(c2);
}

/* --- interrupt channel ------------------------------------------------------------------------------- */

static uint32_t enable_srq(vxi_conn_t *c, uint32_t lid, bool on, const char *handle, uint32_t *stat)
{
	xdr_out_t o = call(CORE, 1, ENABLE_SRQ);
	xdr_put_u32(&o, lid);
	xdr_put_u32(&o, on);
	xdr_put_opaque(&o, handle, (uint32_t)strlen(handle));
	send(c, &o);
	xdr_in_t in = reply_stat(c, stat);
	return *stat ? 0 : xdr_u32(&in);
}

static uint32_t srq_on(vxi_conn_t *c, uint32_t lid, bool on, const char *handle)
{
	uint32_t stat, err = enable_srq(c, lid, on, handle, &stat);
	assert(stat == 0);
	return err;
}

static void send_create_intr(vxi_conn_t *c, uint32_t prog, uint32_t vers, uint32_t family)
{
	xdr_out_t o = call(CORE, 1, CREATE_INTR_CHAN);
	xdr_put_u32(&o, 0xC0A80105u); /* 192.168.1.5 */
	xdr_put_u32(&o, 40001);
	xdr_put_u32(&o, prog);
	xdr_put_u32(&o, vers);
	xdr_put_u32(&o, family);
	send(c, &o);
}

static uint32_t intr_reply(vxi_conn_t *c)
{
	xdr_in_t in = reply(c);
	uint32_t err = xdr_u32(&in);
	assert(!in.err && in.pos == in.len);
	return err;
}

/* create_intr_chan whose connection comes up (up) or fails (!up) */
static uint32_t create_intr(vxi_conn_t *c, bool up)
{
	send_create_intr(c, 0x0607B1u, 1, 0);
	spin(100);
	if (s_intr.open && (s_intr.c == c) && !reply_ready(c))
		vxi_intr_result(c, up);
	return intr_reply(c);
}

/* checks device_intr_srq record i: a one-way CALL of DEVICE_INTR v1 proc 30 with the handle */
static void check_srq(int i, const char *handle)
{
	xdr_in_t in = { .p = s_intr.rec[i], .len = s_intr.len[i] };
	assert(xdr_u32(&in) == (0x80000000u | (s_intr.len[i] - 4)));
	xdr_u32(&in); /* xid */
	assert(xdr_u32(&in) == 0 && xdr_u32(&in) == 2);
	assert(xdr_u32(&in) == 0x0607B1u && xdr_u32(&in) == 1 && xdr_u32(&in) == 30);
	for (int k = 0; k < 4; k++)
		assert(xdr_u32(&in) == 0);
	uint32_t n;
	const uint8_t *h = xdr_opaque(&in, &n, 40);
	assert(!in.err && in.pos == in.len && (n == strlen(handle)) && !memcmp(h, handle, n));
}

static void raise_srq(sim_dev_t *d, bool on)
{
	d->srq = on;
	spin(10);
}

static void test_intr(void)
{
	setup();
	sim_dev_t *d = sim_add(5, -1);
	vxi_conn_t *c = vxi_open(VXI_CH_CORE);
	uint32_t l1 = link_ok(c, "gpib0,5"), l2 = link_ok(c, "inst0"), l3 = link_ok(c, "gpib0,5"), stat, stb;
	char longer[42];

	/* enable_srq without a channel: kept, nothing sent (B.6.93, Obs B.6.21) */
	assert(srq_on(c, l1, true, "H1") == 0);
	assert(srq_on(c, 999, true, "H1") == 4);
	memset(longer, 'h', 41);
	longer[41] = '\0';
	assert(enable_srq(c, l1, true, longer, &stat) == 0 && stat == 4); /* handle<40> */
	raise_srq(d, true);
	raise_srq(d, false);
	assert(s_intr.nrec == 0);

	/* create_intr_chan: 8 for UDP, other families, programs and versions, without trying (B.6.85-B.6.88) */
	uint32_t bad[][3] = { { 0x0607B1u, 1, 1 }, { 0x0607B1u, 1, 7 }, { 0x0607B0u, 1, 0 }, { 0x0607B1u, 2, 0 } };
	for (int i = 0; i < 4; i++) {
		send_create_intr(c, bad[i][0], bad[i][1], bad[i][2]);
		assert(intr_reply(c) == 8);
	}
	assert(s_intr.opens == 0);

	/* the reply waits for the connection, to hostAddr:hostPort (B.6.82) */
	send_create_intr(c, 0x0607B1u, 1, 0);
	spin(100);
	assert(!reply_ready(c) && s_intr.open && s_intr.ip == 0xC0A80105u && s_intr.port == 40001);
	vxi_intr_result(c, true);
	assert(intr_reply(c) == 0);
	assert(create_intr(c, true) == 29 && s_intr.opens == 1); /* one channel per connection (B.2.9, B.6.89) */

	/* the FALSE to TRUE edge, once per enabled link (VXI-11.2 B.4.13, B.4.15) */
	assert(srq_on(c, l2, true, "second") == 0);
	raise_srq(d, true);
	assert(s_intr.nrec == 2);
	check_srq(0, "H1");
	check_srq(1, "second");
	spin(1000);
	assert(s_intr.nrec == 2); /* still true: no more */
	assert(generic(c, READSTB, l1, &stb) == 0 && stb == 0x40 && !d->srq); /* the poll clears it */
	raise_srq(d, true);
	assert(s_intr.nrec == 4);

	/* enabled while SRQ is true: sent at once, but only on a disabled to enabled change (VXI-11.2 B.4.14) */
	assert(srq_on(c, l3, true, "") == 0);
	assert(s_intr.nrec == 5);
	check_srq(4, "");
	assert(srq_on(c, l3, true, "new") == 0 && s_intr.nrec == 5);
	assert(srq_on(c, l3, false, "") == 0 && srq_on(c, l2, false, "") == 0);
	raise_srq(d, false);
	raise_srq(d, true);
	assert(s_intr.nrec == 6);
	check_srq(5, "H1");

	/* the same with the lock held elsewhere (B.6.95) */
	vxi_conn_t *c2 = vxi_open(VXI_CH_CORE);
	uint32_t lx = link_ok(c2, "gpib0,5");
	assert(lock(c2, lx, 0, 0) == 0);
	assert(srq_on(c, l2, true, "x") == 0 && s_intr.nrec == 7);
	vxi_close(c2);

	/* destroy_intr_chan: 0, then 6; the links stay enabled, but nothing goes out (B.6.91, B.6.92, B.6.110) */
	xdr_out_t o = call(CORE, 1, DESTROY_INTR_CHAN);
	send(c, &o);
	assert(intr_reply(c) == 0 && s_intr.closes == 1 && !s_intr.open);
	o = call(CORE, 1, DESTROY_INTR_CHAN);
	send(c, &o);
	assert(intr_reply(c) == 6);
	raise_srq(d, false);
	raise_srq(d, true);
	assert(s_intr.nrec == 7);

	/* a new channel: the enable states held (Obs B.6.21) */
	raise_srq(d, false);
	assert(create_intr(c, true) == 0 && s_intr.opens == 2);
	raise_srq(d, true);
	assert(s_intr.nrec == 9);

	/* an SRQ another front end polls away between two passes still reaches the client (USBTMC polls on SRQ);
	 * one it polls after we saw it doesn't send a second event */
	raise_srq(d, false);
	int nrec = s_intr.nrec;
	uint8_t sb = 0;
	gpib_job_t sp = { .op = GPIB_OP_SPOLL, .addr = 5, .buf = &sb, .timeout_ms = 1000 };
	d->srq = true;
	assert(gpib_submit(&sp, GPIB_OWNER_TMC));
	while (sp.status == GPIB_PENDING)
		gpib_task();
	assert((sp.status == GPIB_OK) && (sb & 0x40) && !d->srq);
	spin(10);
	assert(s_intr.nrec == nrec + 2); /* l1 and l2 enabled */
	raise_srq(d, true);
	assert(s_intr.nrec == nrec + 4);
	assert(gpib_submit(&sp, GPIB_OWNER_TMC));
	spin(1000);
	assert((sb & 0x40) && (s_intr.nrec == nrec + 4));

	/* a channel the client dropped is gone: destroy answers 6, create works again */
	vxi_intr_result(c, false);
	o = call(CORE, 1, DESTROY_INTR_CHAN);
	send(c, &o);
	assert(intr_reply(c) == 6 && s_intr.closes == 1);
	s_intr.open = false;

	/* failures: refused, couldn't even try, no answer in time (B.6.83) */
	assert(create_intr(c, false) == 6);
	s_intr.open = false;
	s_intr.refuse = true;
	assert(create_intr(c, true) == 6);
	s_intr.refuse = false;
	send_create_intr(c, 0x0607B1u, 1, 0);
	spin(100);
	assert(!reply_ready(c));
	sim_now_us += 3100000;
	assert(intr_reply(c) == 6 && s_intr.closes == 2 && !s_intr.open);

	/* closing the core connection closes the channel (B.4.5) */
	assert(create_intr(c, true) == 0);
	vxi_close(c);
	assert(s_intr.closes == 3 && !s_intr.open);
}

static void test_bad_input(void)
{
	setup();
	vxi_conn_t *c = vxi_open(VXI_CH_CORE);
	xdr_out_t o = call(CORE, 1, CREATE_LINK);
	s_req[11] = 1; /* REPLY instead of CALL */
	send(c, &o);
	assert(vxi_failed(c) && !reply_ready(c));
	vxi_close(c);

	c = vxi_open(VXI_CH_CORE);
	uint8_t huge[4] = { 0x80, 0x20, 0x00, 0x00 }; /* 2 MB record */
	vxi_rx(c, huge, 4);
	assert(vxi_failed(c));
	vxi_close(c);

	/* a record too big for rx that isn't a device_write */
	c = vxi_open(VXI_CH_CORE);
	o = call(CORE, 1, CREATE_LINK);
	static char name[3000];
	memset(name, 'g', sizeof(name) - 1);
	xdr_put_u32(&o, 0);
	xdr_put_u32(&o, 0);
	xdr_put_u32(&o, 0);
	xdr_put_opaque(&o, name, sizeof(name) - 1);
	uint32_t body = o.len - 4;
	s_req[0] = (uint8_t)(0x80 | (body >> 24));
	s_req[1] = (uint8_t)(body >> 16);
	s_req[2] = (uint8_t)(body >> 8);
	s_req[3] = (uint8_t)body;
	vxi_rx(c, s_req, o.len);
	assert(vxi_failed(c) && !reply_ready(c)); /* dropped once rx is full */
	vxi_close(c);

	c = vxi_open(VXI_CH_CORE);
	o = call(CORE, 1, CREATE_LINK);
	s_req[15] = 3; /* RPC version 3 */
	send(c, &o);
	uint32_t n;
	const uint8_t *p = vxi_tx(c, &n);
	xdr_in_t in = { .p = p, .len = n };
	xdr_u32(&in);
	assert(xdr_u32(&in) == s_xid && xdr_u32(&in) == 1 && xdr_u32(&in) == 1 && xdr_u32(&in) == 0);
	vxi_tx_done(c, n);
	vxi_close(c);

	/* every connection taken */
	vxi_conn_t *all[VXI_MAX_CONNS];
	for (int i = 0; i < VXI_MAX_CONNS; i++)
		assert((all[i] = vxi_open(VXI_CH_CORE)) != NULL);
	assert(vxi_open(VXI_CH_CORE) == NULL);
	for (int i = 0; i < VXI_MAX_CONNS; i++)
		vxi_close(all[i]);
}

/* findings of the v0.4.0 pre-release review */
static void test_review(void)
{
	char data[64];
	uint32_t reason = 0, err = 99;

	/* a device link's clear sends MTA (IEEE 488.2 16.2.2), which untalks an interface link's talker and ends its hold */
	setup();
	sim_dev_t *a = sim_add(5, -1);
	sim_add(6, -1);
	vxi_conn_t *c = vxi_open(VXI_CH_CORE), *c2 = vxi_open(VXI_CH_CORE);
	uint32_t li = link_ok(c, "gpib0"), lb = link_ok(c2, "gpib0,6");
	sim_answer(a, "42\n", true);
	assert(gpib_cmds(c, li, "\x3F\x20\x45") == 0); /* UNL MLA TAD 5 */
	assert(generic(c2, CLEAR, lb, NULL) == 0 && !gpib_holds_bus(GPIB_OWNER_VXI));
	assert(gpib_cmds(c, li, "\x3F\x20\x45") == 0);
	send_read(c, li, 100, 2000, -1);
	assert(read_reply(c, data, &reason) == 0 && !strcmp(data, "42\n"));

	/* a `net vxi` name that starts like a built-in one */
	strcpy(settings.vxi_intf, "gpib1");
	assert(create_link(c, "gpib1,5", false, &err) && err == 0);
	memset(settings.vxi_intf, 0, sizeof(settings.vxi_intf));
	vxi_close(c);
	vxi_close(c2);

	/* an io_timeout just below 2^31 waits (as infinite), not "expired" from a wrapped deadline */
	setup();
	sim_add(5, -1);
	c = vxi_open(VXI_CH_CORE);
	uint32_t l = link_ok(c, "inst0");
	send_read(c, l, 100, 0x7FFFFFFEu, -1);
	spin(3000);
	assert(!reply_ready(c));
	vxi_close(c);

	/* a lock taken while the holder's next chunk is on the bus: the chunk ends normally, then the message */
	setup();
	a = sim_add(5, -1);
	c = vxi_open(VXI_CH_CORE);
	c2 = vxi_open(VXI_CH_CORE);
	l = link_ok(c, "inst0");
	lb = link_ok(c2, "gpib0,5");
	assert(write_end(c, l, "Q?\n") == 0);
	sim_answer(a, "0123456789abcdef\n", true);
	send_read(c, l, 5, 10000, -1);
	assert(read_reply(c, data, &reason) == 0 && !strcmp(data, "01234") && gpib_holds_bus(GPIB_OWNER_VXI));
	a->slow = 20000;
	send_read(c, l, 5, 10000, -1);
	spin(20);
	assert(lock(c2, lb, 0, 0) == 0);
	assert(!reply_ready(c)); /* still on the bus */
	assert(read_reply(c, data, &reason) == 0 && !strcmp(data, "56789"));
	spin(100);
	assert(!gpib_holds_bus(GPIB_OWNER_VXI));
	a->slow = 0;
	vxi_close(c);
	vxi_close(c2);

	/* send command with TCT: refused as pass control is, nothing on the bus */
	setup();
	a = sim_add(5, -1);
	c = vxi_open(VXI_CH_CORE);
	li = link_ok(c, "gpib0");
	assert(gpib_cmds(c, li, "\x3F\x45\x09") == 17 && a->ncmds == 0);

	/* the interrupt channel goes to the client's own address; enabled before it existed with SRQ already true: no
	 * event when it comes up (VXI-11.2 B.4.15), the next edge sends one */
	vxi_set_peer(c, 0xC0A80109u);
	l = link_ok(c, "inst0");
	assert(srq_on(c, l, true, "early") == 0);
	raise_srq(a, true);
	assert(create_intr(c, true) == 0 && s_intr.ip == 0xC0A80109u);
	spin(1000);
	assert(s_intr.nrec == 0);
	raise_srq(a, false);
	raise_srq(a, true);
	assert(s_intr.nrec == 1);
	check_srq(0, "early");
	vxi_close(c);
}

/* one SRQ, one event: a slow instrument drops SRQ many passes before the serial poll ends, and SRQ may rise in the
 * very pass that serves enable_srq */
static void test_srq_once(void)
{
	static const int slow[] = { 0, 20, 100, 400, 2000 };
	uint32_t stb;
	for (unsigned i = 0; i < sizeof(slow) / sizeof(slow[0]); i++) {
		setup();
		sim_dev_t *d = sim_add(5, -1), *e = sim_add(6, -1);
		vxi_conn_t *c = vxi_open(VXI_CH_CORE);
		uint32_t l = link_ok(c, "gpib0,5");
		assert(srq_on(c, l, true, "H") == 0 && create_intr(c, true) == 0);
		d->slow = slow[i];
		for (int n = 1; n <= 3; n++) {
			raise_srq(d, true);
			assert(s_intr.nrec == n);
			assert(generic(c, READSTB, l, &stb) == 0 && stb == 0x40);
			spin(1000);
			assert(s_intr.nrec == n);
		}
		/* after the poll, a quick one by another front end that clears a new SRQ between two passes still counts */
		uint8_t sb = 0;
		gpib_job_t sp = { .op = GPIB_OP_SPOLL, .addr = 5, .buf = &sb, .timeout_ms = 1000 };
		d->srq = true;
		assert(gpib_submit(&sp, GPIB_OWNER_TMC));
		while (sp.status == GPIB_PENDING)
			gpib_task();
		spin(10);
		assert((sb & 0x40) && s_intr.nrec == 4);

		/* another instrument's SRQ that rises once the polled one has dropped its own, the poll still running */
		raise_srq(d, true);
		assert(s_intr.nrec == 5);
		assert(gpib_submit_priority(&sp));
		for (int k = 0; (k < 100000) && d->srq; k++)
			spin(1);
		spin(1);
		bool running = sp.status == GPIB_PENDING;
		raise_srq(e, true);
		spin(20000);
		assert(sp.status == GPIB_OK && s_intr.nrec == 6);
		assert(running || (slow[i] < 400)); /* the slow ones do test it */
		vxi_close(c);
	}

	setup();
	sim_dev_t *d = sim_add(5, -1);
	vxi_conn_t *c = vxi_open(VXI_CH_CORE);
	uint32_t l = link_ok(c, "gpib0,5");
	assert(create_intr(c, true) == 0);
	spin(10);
	d->srq = true; /* no vxi_task() between this and the call */
	assert(srq_on(c, l, true, "H") == 0);
	spin(1000);
	assert(s_intr.nrec == 1);
	vxi_close(c);

	setup(); /* the same for the channel coming up */
	d = sim_add(5, -1);
	c = vxi_open(VXI_CH_CORE);
	l = link_ok(c, "gpib0,5");
	assert(srq_on(c, l, true, "H") == 0);
	send_create_intr(c, 0x0607B1u, 1, 0);
	spin(10);
	d->srq = true;
	vxi_intr_result(c, true);
	assert(intr_reply(c) == 0);
	spin(1000);
	assert(s_intr.nrec == 1);
	vxi_close(c);
}

/* a device link's message left open keeps no other link out, a lock does; docmd ends it or leaves it alone */
static void test_open_message(void)
{
	char data[64];
	uint32_t reason;
	setup();
	sim_dev_t *a = sim_add(5, -1);
	vxi_conn_t *c = vxi_open(VXI_CH_CORE), *c2 = vxi_open(VXI_CH_CORE), *c3 = vxi_open(VXI_CH_CORE);
	uint32_t l = link_ok(c, "gpib0,5"), lb = link_ok(c2, "gpib0,5"), li = link_ok(c3, "gpib0");

	sim_answer(a, "0123456789abcdefghijklmnop\n", true);
	send_read(c, l, 5, 2000, -1);
	assert(read_reply(c, data, &reason) == 0 && !strcmp(data, "01234") && reason == 1);
	assert(lock(c, l, 0, 0) == 0);
	send_read(c2, lb, 5, 100, -1);
	assert(read_reply(c2, data, &reason) == 11);
	assert(simple(c, UNLOCK, l) == 0);
	send_read(c2, lb, 2, 2000, -1); /* another connection, then another link of the same one */
	assert(read_reply(c2, data, &reason) == 0 && !strcmp(data, "56"));
	send_read(c, link_ok(c, "gpib0,5"), 1, 2000, -1);
	assert(read_reply(c, data, &reason) == 0 && !strcmp(data, "7"));

	/* ATN alone leaves the message, and the hold against other front ends, as they were */
	assert(docmd(c3, li, 0x020002, true, 2, "\0\1", 2) == 0 && docmd(c3, li, 0x020002, true, 2, "\0\0", 2) == 0);
	assert(gpib_holds_bus(GPIB_OWNER_VXI));
	send_read(c, l, 2, 2000, -1);
	assert(read_reply(c, data, &reason) == 0 && !strcmp(data, "89"));

	/* UNL UNT and IFC end the hold; the rest of the answer is still the instrument's to send */
	assert(gpib_cmds(c3, li, "\x3F\x5F") == 0 && !gpib_holds_bus(GPIB_OWNER_VXI) && !a->talker);
	send_read(c, l, 5, 2000, -1);
	assert(read_reply(c, data, &reason) == 0 && !strcmp(data, "abcde"));
	int ifc = a->ifc;
	assert(docmd(c3, li, 0x020010, true, 1, "", 0) == 0 && a->ifc == ifc + 1 && !gpib_holds_bus(GPIB_OWNER_VXI));
	send_read(c2, lb, 5, 2000, -1);
	assert(read_reply(c2, data, &reason) == 0 && !strcmp(data, "fghij"));

	/* a write left open: the same */
	send_read(c2, lb, 100, 2000, -1);
	assert(read_reply(c2, data, &reason) == 0);
	assert(write_flags(c, l, "PART", 0) == 0 && gpib_holds_bus(GPIB_OWNER_VXI));
	assert(gpib_cmds(c3, li, "\x3F\x5F") == 0 && !gpib_holds_bus(GPIB_OWNER_VXI) && !a->listener);

	/* the open message's link goes while an ATN docmd is on its way: nobody is left holding the bus */
	assert(write_flags(c, l, "PART", 0) == 0);
	send_docmd(c3, li, 0x020002, true, 2, "\0\1", 2);
	vxi_task(); /* its job is queued */
	vxi_close(c);
	xdr_in_t in = reply(c3);
	assert(xdr_u32(&in) == 0);
	spin(20000);
	assert(!gpib_holds_bus(GPIB_OWNER_VXI) && !a->listener);
	assert(write_end(c2, lb, "X\n") == 0);

	/* a connection cut with its docmd, or its serial poll, on the bus or just done: the open message's hold is gone
	 * from the bus, so its link mustn't keep the others waiting */
	for (int k = 0; k < 3; k++) {
		c = vxi_open(VXI_CH_CORE);
		l = link_ok(c, "gpib0,5");
		assert(write_flags(c, l, "PART", 0) == 0 && gpib_holds_bus(GPIB_OWNER_VXI));
		a->slow = 2000;
		if (k < 2) {
			send_docmd(c3, li, 0x020000, true, 1, "\x3F\x5F", 2);
		} else {
			uint32_t lp = link_ok(c3, "gpib0,5");
			xdr_out_t o = call(CORE, 1, READSTB);
			xdr_put_u32(&o, lp);
			xdr_put_u32(&o, 0);
			xdr_put_u32(&o, 0);
			xdr_put_u32(&o, 2000);
			send(c3, &o);
		}
		vxi_task();
		for (int n = 0; n < ((k == 1) ? 200 : 2); n++) /* k 1: the job ends, vxi_task() hasn't seen it */
			gpib_task();
		a->slow = 0;
		vxi_close(c3);
		assert(write_end(c2, lb, "Y\n") == 0);
		c3 = vxi_open(VXI_CH_CORE);
		li = link_ok(c3, "gpib0");
		vxi_close(c);
	}
	vxi_close(c2);
	vxi_close(c3);
}

int main(void)
{
	test_portmap();
	test_portmap_udp();
	test_write_read();
	test_byte_by_byte_and_fragments();
	test_addresses();
	test_control();
	test_locks();
	test_timeout_and_abort();
	test_abort_channel_closes();
	test_bus_sharing();
	test_hold();
	test_conformance();
	test_interface();
	test_intr();
	test_bad_input();
	test_review();
	test_srq_once();
	test_open_message();
	puts("vxi11: all tests passed");
	return 0;
}
