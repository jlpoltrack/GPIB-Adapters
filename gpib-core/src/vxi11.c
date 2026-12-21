/* VXI-11 (VXIbus Consortium, VXI-11 rev 1.0) over ONC RPC v2 (RFC 5531), TCP record marking. One call per
 * connection at a time: a complete record is served, and the next one is only read once its reply has gone out.
 * Calls that need the bus wait their turn (one VXI-11 job on the bus at a time), then reply from vxi_task(). */

#include <string.h>
#include "vxi11.h"
#include "xdr.h"
#include "gpib_bus.h"
#include "instr.h"
#include "settings.h"
#include "board.h"
#include "trace.h"

/* ONC RPC */
#define RPC_CALL         0u
#define RPC_REPLY        1u
#define MSG_ACCEPTED     0u
#define MSG_DENIED       1u
#define RPC_MISMATCH     0u
#define ACCEPT_SUCCESS   0u
#define PROG_UNAVAIL     1u
#define PROG_MISMATCH    2u
#define PROC_UNAVAIL     3u
#define GARBAGE_ARGS     4u
#define AUTH_MAX         400u

#define PMAP_PROG        100000u
#define PMAP_VERS        2u
#define PMAP_NULL        0u
#define PMAP_GETPORT     3u
#define PMAP_DUMP        4u
#define IPPROTO_TCP      6u
#define IPPROTO_UDP      17u

#define CORE_PROG        0x0607AFu
#define ABORT_PROG       0x0607B0u
#define INTR_PROG        0x0607B1u /* DEVICE_INTR: our calls to the client (VXI-11 B.3.1) */
#define VXI_VERS         1u
#define DEVICE_TCP       0u        /* Device_AddrFamily */
#define DEVICE_INTR_SRQ  30u
#define HANDLE_MAX       40u       /* device_enable_srq's handle<40> */
#define INTR_CONNECT_MS  3000u     /* create_intr_chan gives up (error 6) when the client hasn't answered by then */

enum {
	CREATE_LINK = 10, DEVICE_WRITE, DEVICE_READ, DEVICE_READSTB, DEVICE_TRIGGER, DEVICE_CLEAR, DEVICE_REMOTE,
	DEVICE_LOCAL, DEVICE_LOCK, DEVICE_UNLOCK, DEVICE_ENABLE_SRQ, DEVICE_DOCMD = 22, DESTROY_LINK,
	CREATE_INTR_CHAN = 25, DESTROY_INTR_CHAN,
};
#define DEVICE_ABORT     1u

enum {
	ERR_NONE = 0, ERR_SYNTAX = 1, ERR_NOT_ACCESSIBLE = 3, ERR_INVALID_LINK = 4, ERR_PARAMETER = 5,
	ERR_NO_CHANNEL = 6, ERR_NOT_SUPPORTED = 8, ERR_RESOURCES = 9, ERR_LOCKED = 11, ERR_NO_LOCK = 12,
	ERR_IO_TIMEOUT = 15, ERR_IO = 17, ERR_ADDRESS = 21, ERR_ABORT = 23, ERR_CHANNEL_EXISTS = 29,
};

/* device_docmd on an interface link (VXI-11.2 table B.1) */
#define CMD_SEND         0x020000u
#define CMD_STATUS       0x020001u
#define CMD_ATN          0x020002u
#define CMD_REN          0x020003u
#define CMD_PASS         0x020004u
#define CMD_ADDR         0x02000Au
#define CMD_IFC          0x020010u
#define CMD_SEND_MAX     128u
#define TCT              0x09u       /* take control, refused in a send command as pass control is */

#define FLAG_WAITLOCK    0x01u
#define FLAG_END         0x08u
#define FLAG_TERMCHRSET  0x80u
#define REASON_REQCNT    1u
#define REASON_CHR       2u
#define REASON_END       4u

#define DEVICE_NAME_MAX  64u
#define FOREVER          0x40000000u /* io_timeout or lock_timeout from here on (12 days): no timeout; nearer
                                        2^31 a deadline plus JOB_GRACE_MS or a bus delay wraps to "expired" */
#define INFINITE_IO_MS   120000u     /* an infinite io_timeout gets this (the E5810's default), so a silent
                                        instrument can't hold the bus for every front end */
#define JOB_GRACE_MS     500u        /* past io_timeout before a queued or late job is aborted: room for the
                                        bus job's own timeout and settling delays */

#define RX_MAX        (VXI_MAX_DATA + 2u * AUTH_MAX + 128u)
#define DISCARD_MAX   0x100000u          /* the largest record fragment taken (and discarded) past RX_MAX */
#define REPLY_HDR     28u                /* record mark, xid, REPLY, MSG_ACCEPTED, verifier (2 words), SUCCESS */
#define READ_DATA_OFS (REPLY_HDR + 12u)  /* + error, reason, data length */
#define TX_MAX        (READ_DATA_OFS + VXI_MAX_DATA + 4u)

typedef struct {
	bool        used, locked;
	bool        intf;               /* a link to the interface (VXI-11.2 B.1.3); addr is then GPIB_NO_ADDR */
	bool        srq_on;             /* device_enable_srq; kept with or without an interrupt channel (Obs B.6.21) */
	bool        end_after;          /* locked out while its connection's job ran: job_done ends the message */
	uint8_t     addr;
	uint8_t     handle_len;
	uint8_t     handle[HANDLE_MAX]; /* sent back unchanged in device_intr_srq (B.6.111) */
	uint32_t    id;
	vxi_conn_t *conn;
} link_t;

typedef enum {
	ST_IDLE,      /* no call, or replied */
	ST_WAIT_LOCK, /* another link holds the device lock (waitlock) */
	ST_WAIT_BUS,  /* waiting for the bus */
	ST_WAIT_PRIO, /* serial poll waiting for the priority slot */
	ST_JOB,       /* GPIB job running */
	ST_WAIT_INTR, /* create_intr_chan: the interrupt connection is being made */
} stage_t;

typedef enum { INTR_NONE, INTR_CONNECTING, INTR_UP } intr_t;

struct vxi_conn {
	bool     used, failed, ready; /* ready: a complete record waits in rx */
	bool     overflow;            /* the record outgrew rx: an oversized device_write, its data discarded */
	uint8_t  ch;
	uint8_t  intr;                /* intr_t: this core connection's interrupt channel (VXI-11 B.2.9) */
	uint32_t peer;                /* the client's address (vxi_set_peer), 0 = unknown */
	bool     linked;              /* core: a create_link succeeded, so the client knows the abort port */
	bool     abort_used;          /* abort: cores come from its device_abort calls, no longer from the address */
	uint32_t cores;               /* abort: bit per s_conns[] core connection it may serve; closed with the last */
	/* record marking */
	uint8_t  mark[4], nmark;
	bool     frag_last;
	uint32_t frag_left;
	uint8_t  rx[RX_MAX];
	uint32_t rx_len;
	uint8_t  tx[TX_MAX];
	uint32_t tx_len, tx_pos;
	/* the call being served */
	stage_t  stage;
	uint32_t xid, proc, flags;
	uint32_t io_timeout, io_deadline, lock_deadline;
	bool     io_forever, lock_forever, aborted;
	bool     io_expired;  /* io_timeout ran out with the job still queued or running: it was aborted, reply 15 */
	link_t  *link;
	const uint8_t *wdata;
	uint32_t wlen, rsize;
	uint8_t  term, stb;
	uint32_t cmd, dsize, dval; /* device_docmd: cmd, datasize, data_in's value (2 or 4 bytes) */
	bool     norder;      /* device_docmd: network_order, the byte order of data_in and data_out */
	gpib_job_t job;   /* the link's bus jobs; destroy_link ends a message left open through it */
	gpib_job_t spoll; /* serial polls: a priority job, so it must not take over job's owner */
};

static gpib_job_t *cur_job(vxi_conn_t *c)
{
	return (c->proc == DEVICE_READSTB) ? &c->spoll : &c->job;
}

static vxi_conn_t  s_conns[VXI_MAX_CONNS];
static link_t      s_links[VXI_MAX_LINKS];
static uint32_t    s_next_lid;
static vxi_conn_t *s_bus;         /* connection whose job is on the bus */
static link_t     *s_holder;      /* link that left its instrument addressed (a message split over calls) */
static uint8_t     s_rr;
static bool        s_hold;        /* vxi_hold_bus(): the board's instrument search still has the bus */
static bool        s_srq;         /* the SRQ line at the last vxi_task() */
static uint32_t    s_rqs;         /* gpib_rqs_count() at the last vxi_task() */
static bool        s_srq_polled;  /* an SRQ already reported fell during a serial poll that hasn't ended yet */
static bool        s_ren;         /* REN for our jobs: docmd REN control turns it off, device_remote on */
static uint32_t    s_intr_xid;

/* for trace notes: "#2" is s_conns[2] */
static unsigned num(const vxi_conn_t *c)
{
	return (unsigned)(c - s_conns);
}

static const char *proc_name(uint32_t proc)
{
	static const char *const n[] = { "create_link", "write", "read", "readstb", "trigger", "clear", "remote", "local",
	                                 "lock", "unlock", "enable_srq", "?", "docmd", "destroy_link" };
	return ((proc >= CREATE_LINK) && (proc <= DESTROY_LINK)) ? n[proc - CREATE_LINK] : "?";
}

static const char *const s_chan[] = { [VXI_CH_PORTMAP] = "portmapper", [VXI_CH_CORE] = "core", [VXI_CH_ABORT] = "abort" };

/* garbage on the stream, or an abort channel without its core: the shim closes the connection */
static void fail(vxi_conn_t *c, const char *why)
{
	if (!c->failed)
		trace_note("VXI #%u %s: %s, closing", num(c), s_chan[c->ch], why);
	c->failed = true;
}

static bool expired(uint32_t deadline)
{
	return (int32_t)(board_millis() - deadline) >= 0;
}

/* --- replies ---------------------------------------------------------------------------------------- */

/* an accepted reply; with_mark leaves room for the TCP record mark (filled in by end_reply()) */
static xdr_out_t begin_reply(uint8_t *buf, uint32_t max, uint32_t xid, uint32_t stat, bool with_mark)
{
	xdr_out_t o = { .p = buf, .max = max };
	if (with_mark)
		xdr_put_u32(&o, 0);
	xdr_put_u32(&o, xid);
	xdr_put_u32(&o, RPC_REPLY);
	xdr_put_u32(&o, MSG_ACCEPTED);
	xdr_put_u32(&o, 0); /* verifier: AUTH_NONE, empty */
	xdr_put_u32(&o, 0);
	xdr_put_u32(&o, stat);
	return o;
}

/* queues the reply and retires the call and its record */
static void end_reply(vxi_conn_t *c, xdr_out_t *o)
{
	uint32_t n = o->len - 4u;
	c->tx[0] = (uint8_t)(0x80u | (n >> 24)); /* last fragment */
	c->tx[1] = (uint8_t)(n >> 16);
	c->tx[2] = (uint8_t)(n >> 8);
	c->tx[3] = (uint8_t)n;
	c->tx_len = o->len;
	c->tx_pos = 0;
	c->stage = ST_IDLE;
	c->link = NULL;
	c->ready = false;
	c->overflow = false;
	c->rx_len = 0;
}

static void reply_empty(vxi_conn_t *c)
{
	xdr_out_t o = begin_reply(c->tx, TX_MAX, c->xid, ACCEPT_SUCCESS, true);
	end_reply(c, &o);
}

static void reply_status(vxi_conn_t *c, uint32_t stat)
{
	xdr_out_t o = begin_reply(c->tx, TX_MAX, c->xid, stat, true);
	if (stat == PROG_MISMATCH) {
		xdr_put_u32(&o, (c->ch == VXI_CH_PORTMAP) ? PMAP_VERS : VXI_VERS);
		xdr_put_u32(&o, (c->ch == VXI_CH_PORTMAP) ? PMAP_VERS : VXI_VERS);
	}
	end_reply(c, &o);
}

/* the result of c->proc, in its own layout; a read's data is already in place at READ_DATA_OFS */
static void reply_result(vxi_conn_t *c, uint32_t err, uint32_t n, uint32_t reason)
{
	xdr_out_t o = begin_reply(c->tx, TX_MAX, c->xid, ACCEPT_SUCCESS, true);
	xdr_put_u32(&o, err);
	switch (c->proc) {
	case CREATE_LINK: /* n: the link id */
		c->linked |= !err;
		xdr_put_u32(&o, n);
		xdr_put_u32(&o, VXI_ABORT_PORT);
		xdr_put_u32(&o, VXI_MAX_DATA);
		break;
	case DEVICE_WRITE:
		xdr_put_u32(&o, n);
		break;
	case DEVICE_READ:
		xdr_put_u32(&o, reason);
		xdr_put_u32(&o, n);
		memset(&c->tx[READ_DATA_OFS + n], 0, xdr_pad(n) - n);
		o.len = READ_DATA_OFS + xdr_pad(n);
		break;
	case DEVICE_READSTB:
		xdr_put_u32(&o, c->stb);
		break;
	case DEVICE_DOCMD: /* data_out: bus status's answer (in dval), data_in again, or none (VXI-11.2 B.5.5-B.5.11) */
		if (err || (c->cmd == CMD_IFC)) {
			xdr_put_u32(&o, 0);
		} else if (c->cmd == CMD_STATUS) {
			uint8_t v[2] = { (uint8_t)(c->norder ? 0 : c->dval), (uint8_t)(c->norder ? c->dval : 0) };
			xdr_put_opaque(&o, v, 2);
		} else {
			xdr_put_opaque(&o, c->wdata, c->wlen);
		}
		break;
	default:
		break;
	}
	end_reply(c, &o);
}

/* --- links and locks -------------------------------------------------------------------------------- */

static link_t *find_link(uint32_t id)
{
	for (unsigned i = 0; i < VXI_MAX_LINKS; i++)
		if (s_links[i].used && (s_links[i].id == id))
			return &s_links[i];
	return NULL;
}

static bool lock_conflict(const link_t *l)
{
	for (unsigned i = 0; i < VXI_MAX_LINKS; i++) {
		const link_t *o = &s_links[i];
		if (o->used && o->locked && (o != l) && (o->addr == l->addr))
			return true;
	}
	return false;
}

/* a message left open over several calls ends here: gpib_bus unaddresses the instrument */
static void end_message(link_t *l)
{
	if (l == s_holder) {
		s_holder = NULL;
		gpib_abort(&l->conn->job);
	}
}

static void destroy_link(link_t *l)
{
	end_message(l);
	l->used = false;
}

static bool all_in(const char *s, uint32_t n, char lo, char hi)
{
	for (uint32_t i = 0; i < n; i++)
		if ((s[i] < lo) || (s[i] > hi))
			return false;
	return true;
}

/* b, n: the lower-case name up to its first comma */
static bool interface_name(const char *b, uint32_t n)
{
	/* gpib0 is the only built-in gpib name (VXI-11.2 B.1.2); gpib1... only as a `net vxi` name, checked below */
	if ((n >= 4) && !strncmp(b, "gpib", 4) && all_in(&b[4], n - 4, '0', '0'))
		return true;
	if ((n >= 4) && !strncmp(b, "hpib", 4) && all_in(&b[4], n - 4, '0', '9')) /* hpib, hpib7: older HP names */
		return true;
	if ((n == 5) && !strncmp(b, "inst0", 5)) /* R&S VISA and others: inst0,PAD */
		return true;
	uint32_t m = 0;
	while ((m < sizeof(settings.vxi_intf)) && settings.vxi_intf[m])
		m++;
	if (!m || (m != n))
		return false;
	for (uint32_t i = 0; i < n; i++)
		if ((char)(settings.vxi_intf[i] | 0x20) != b[i]) /* letters and digits only: | 0x20 lower-cases */
			return false;
	return true;
}

/* "inst0" is the instrument auto-ID found; "<interface>,PAD[,SAD]" any address, SAD 0-6 or 96-102, where the
 * interface is gpib0, gpib, hpibN, inst0 or the name set by 'net vxi'; the interface name alone (not inst0) is a
 * link to the interface: *addr GPIB_NO_ADDR. Returns ERR_NONE, ERR_ADDRESS (no such GPIB address) or
 * ERR_NOT_ACCESSIBLE. */
static uint32_t parse_device(const uint8_t *s, uint32_t n, uint8_t *addr)
{
	char b[DEVICE_NAME_MAX + 1];
	unsigned v[2] = { 0, 0 }, nv = 0;
	uint32_t i = 0;

	for (uint32_t k = 0; k < n; k++)
		b[k] = (char)(((s[k] >= 'A') && (s[k] <= 'Z')) ? (s[k] + 32) : s[k]);
	b[n] = '\0';

	if (!strcmp(b, "inst0")) {
		if (s_hold)
			return ERR_NOT_ACCESSIBLE; /* the instrument search hasn't found it yet */
		*addr = gpib_addr;
		return ERR_NONE;
	}
	while ((i < n) && (b[i] != ','))
		i++;
	if (!interface_name(b, i))
		return ERR_NOT_ACCESSIBLE;
	if (i == n) { /* VXI-11.2 B.1.3 */
		*addr = GPIB_NO_ADDR;
		return ERR_NONE;
	}
	while ((i < n) && (b[i] == ',') && (nv < 2)) {
		bool digits = false;
		for (i++; (i < n) && (b[i] >= '0') && (b[i] <= '9') && (v[nv] < 1000u); i++, digits = true)
			v[nv] = v[nv] * 10u + (unsigned)(b[i] - '0');
		if (!digits)
			return ERR_NOT_ACCESSIBLE;
		nv++;
	}
	if ((i != n) || (nv == 0))
		return ERR_NOT_ACCESSIBLE;
	if (nv == 2) {
		if ((v[1] >= 96u) && (v[1] <= 126u))
			v[1] -= 96u;
		if (v[1] > 30u)
			return ERR_ADDRESS;
		if (v[1] > 6u) /* a real address, but gpib-core's address byte holds only 0-6 */
			return ERR_NOT_ACCESSIBLE;
	}
	if ((v[0] == gpib_address()) || (v[0] > 30u)) /* the adapter's own address: 0 unless docmd set another */
		return ERR_ADDRESS;
	if (nv == 2)
		v[0] |= (v[1] + 1u) << 5;
	*addr = (uint8_t)v[0];
	return ERR_NONE;
}

/* --- core channel ----------------------------------------------------------------------------------- */

static void start_call(vxi_conn_t *c);

static uint32_t new_lid(void)
{
	if (++s_next_lid == 0) /* 0 is never a link: pyvisa-py takes it for none */
		s_next_lid = 1;
	return s_next_lid;
}

static void create_link(vxi_conn_t *c, xdr_in_t *in)
{
	(void)xdr_u32(in); /* clientId */
	bool lock = xdr_u32(in) != 0;
	uint32_t lock_timeout = xdr_u32(in);
	uint32_t n;
	const uint8_t *name = xdr_opaque(in, &n, RX_MAX);
	if (in->err) {
		reply_status(c, GARBAGE_ARGS);
		return;
	}

	uint8_t addr = 0;
	uint32_t err = (n > DEVICE_NAME_MAX) ? ERR_NOT_ACCESSIBLE : parse_device(name, n, &addr);
	link_t *l = NULL;
	for (unsigned i = 0; !err && (i < VXI_MAX_LINKS) && !l; i++)
		if (!s_links[i].used)
			l = &s_links[i];
	if (!err && !l)
		err = ERR_RESOURCES;
	if (err) {
		trace_note("VXI #%u create_link \"%.*s\": error %lu", num(c), (int)((n < 40) ? n : 40), (const char *)name,
		           (unsigned long)err);
		reply_result(c, err, 0, 0);
		return;
	}

	*l = (link_t){ .used = true, .intf = addr == GPIB_NO_ADDR, .addr = addr, .id = new_lid(), .conn = c };
	if (l->intf)
		trace_note("VXI #%u link %lu \"%.*s\" (interface)", num(c), (unsigned long)l->id, (int)((n < 40) ? n : 40),
		           (const char *)name);
	else
		trace_note("VXI #%u link %lu \"%.*s\" (GPIB %u)", num(c), (unsigned long)l->id, (int)((n < 40) ? n : 40),
		           (const char *)name, addr & 0x1Fu);
	c->link = l;
	if (!lock) {
		reply_result(c, ERR_NONE, l->id, 0);
		return;
	}
	if (lock_conflict(l)) {
		if (!lock_timeout) {
			l->used = false;
			reply_result(c, ERR_LOCKED, 0, 0);
			return;
		}
		c->lock_forever = lock_timeout >= FOREVER;
		c->lock_deadline = board_millis() + lock_timeout; /* the client doesn't know the new link yet */
		c->stage = ST_WAIT_LOCK;
		return;
	}
	start_call(c);
}

/* data_in's length and datasize as table B.1 has them (X: any) */
static bool docmd_sizes(const vxi_conn_t *c, uint32_t len, uint32_t size)
{
	return (c->wlen == len) && ((size == 0) || (c->dsize == size));
}

/* calls this kind of link doesn't take, and docmd arguments that don't fit: no action, error at once
 * (VXI-11.2 B.4.10, B.4.12, B.4.17, B.5.1-B.5.3, B.5.10) */
static uint32_t refused(const vxi_conn_t *c, const link_t *l)
{
	if (c->proc != DEVICE_DOCMD)
		return (l->intf && ((c->proc == DEVICE_READSTB) || (c->proc == DEVICE_REMOTE) || (c->proc == DEVICE_LOCAL)))
		           ? ERR_NOT_SUPPORTED : ERR_NONE;
	if (!l->intf)
		return ERR_NOT_SUPPORTED;
	bool ok;
	switch (c->cmd) {
	case CMD_SEND:
		ok = (c->wlen <= CMD_SEND_MAX) && (c->dsize == 1);
		break;
	case CMD_STATUS: /* table B.2: 1-8 */
		ok = docmd_sizes(c, 2, 2) && (c->dval >= 1) && (c->dval <= 8);
		break;
	case CMD_ATN:
	case CMD_REN:
		ok = docmd_sizes(c, 2, 2);
		break;
	case CMD_PASS:
		ok = docmd_sizes(c, 4, 4);
		break;
	case CMD_ADDR:
		ok = docmd_sizes(c, 4, 4) && (c->dval <= 30);
		break;
	case CMD_IFC:
		ok = docmd_sizes(c, 0, 0);
		break;
	default:
		return ERR_NOT_SUPPORTED;
	}
	return ok ? ERR_NONE : ERR_PARAMETER;
}

/* a call on a link: checks the lock, then runs (or waits for the bus) */
static void link_call(vxi_conn_t *c, uint32_t lid, uint32_t flags, uint32_t lock_timeout, uint32_t io_timeout)
{
	link_t *l = find_link(lid);
	if (!l || (l->conn != c)) {
		reply_result(c, ERR_INVALID_LINK, 0, 0);
		return;
	}
	uint32_t err = refused(c, l);
	if (err) {
		trace_note("VXI #%u link %lu: %s refused, error %lu", num(c), (unsigned long)l->id, proc_name(c->proc),
		           (unsigned long)err);
		reply_result(c, err, 0, 0);
		return;
	}
	c->link = l;
	c->flags = flags;
	c->aborted = false;
	c->io_expired = false;
	c->io_timeout = io_timeout;
	c->lock_forever = lock_timeout >= FOREVER;
	if ((c->proc == DEVICE_LOCK) && l->locked) { /* VXI-11 B.6.72 */
		reply_result(c, ERR_LOCKED, 0, 0);
		return;
	}
	if (lock_conflict(l)) {
		if (!(flags & FLAG_WAITLOCK) || !lock_timeout) {
			reply_result(c, ERR_LOCKED, 0, 0);
			return;
		}
		c->lock_deadline = board_millis() + lock_timeout;
		c->stage = ST_WAIT_LOCK;
		return;
	}
	start_call(c);
}

/* docmds that don't use the bus answer at once; send command, ATN and IFC wait for it (VXI-11.2 B.5.5-B.5.11) */
static void start_docmd(vxi_conn_t *c)
{
	uint32_t v = c->dval;
	switch (c->cmd) {
	case CMD_STATUS: /* table B.2; the adapter is always system controller and controller in charge */
		c->dval = (v == 1) ? gpib_ren_asserted() : (v == 2) ? gpib_srq() : (v == 3) ? gpib_ndac() :
		          (v == 6) ? gpib_talker() : (v == 7) ? gpib_listener() : (v == 8) ? gpib_address() : 1u;
		reply_result(c, ERR_NONE, 0, 0);
		break;
	case CMD_REN:
		s_ren = v != 0;
		gpib_ren(s_ren);
		reply_result(c, ERR_NONE, 0, 0);
		break;
	case CMD_ADDR:
		gpib_set_address((uint8_t)v);
		reply_result(c, ERR_NONE, 0, 0);
		break;
	case CMD_PASS: /* the firmware has no way to take control back: refused without bus action */
		trace_note("VXI #%u pass control: not possible, error 17", num(c));
		reply_result(c, ERR_IO, 0, 0);
		break;
	case CMD_SEND:
		if (!c->wlen) {
			reply_result(c, ERR_NONE, 0, 0);
			break;
		}
		if (memchr(c->wdata, TCT, c->wlen)) { /* take control: as pass control, nothing sent */
			trace_note("VXI #%u send command with TCT: not possible, error 17", num(c));
			reply_result(c, ERR_IO, 0, 0);
			break;
		}
		/* fall through */
	default:
		c->stage = ST_WAIT_BUS;
		break;
	}
}

/* the lock is free: io_timeout counts from here (VXI-11 Obs. B.4.5) */
static void start_call(vxi_conn_t *c)
{
	c->io_forever = c->io_timeout >= FOREVER;
	c->io_deadline = board_millis() + (c->io_forever ? 0 : c->io_timeout);
	switch (c->proc) {
	case CREATE_LINK:
	case DEVICE_LOCK:
		if (s_holder && (s_holder != c->link) && (s_holder->addr == c->link->addr)) {
			/* its link is locked out now, and would hold the bus forever; a job running ends first */
			if (s_bus == s_holder->conn)
				s_holder->end_after = true;
			else
				end_message(s_holder);
		}
		c->link->locked = true;
		reply_result(c, ERR_NONE, c->link->id, 0);
		break;
	case DEVICE_READ:
		if (!c->rsize) /* requestSize 0: done without touching the bus (VXI-11 B.6.23) */
			reply_result(c, ERR_NONE, 0, REASON_REQCNT);
		else
			c->stage = ST_WAIT_BUS;
		break;
	case DEVICE_READSTB:
		c->stage = ST_WAIT_PRIO;
		break;
	case DEVICE_WRITE:
		if (!c->wlen) /* no device action (VXI-11 Obs. B.6.6) */
			reply_result(c, ERR_NONE, 0, 0);
		else
			c->stage = ST_WAIT_BUS;
		break;
	case DEVICE_DOCMD:
		start_docmd(c);
		break;
	default:
		c->stage = ST_WAIT_BUS;
		break;
	}
}

/* --- interrupt channel ------------------------------------------------------------------------------- */

/* a one-way device_intr_srq call to the link's client (VXI-11 B.6.110-B.6.111) */
static void send_srq(link_t *l)
{
	uint8_t rec[4 + 40 + 4 + HANDLE_MAX];
	xdr_out_t o = { .p = rec, .max = sizeof(rec) };

	xdr_put_u32(&o, 0); /* record mark */
	xdr_put_u32(&o, ++s_intr_xid);
	xdr_put_u32(&o, RPC_CALL);
	xdr_put_u32(&o, 2);
	xdr_put_u32(&o, INTR_PROG);
	xdr_put_u32(&o, VXI_VERS);
	xdr_put_u32(&o, DEVICE_INTR_SRQ);
	for (int i = 0; i < 4; i++) /* AUTH_NONE credential and verifier */
		xdr_put_u32(&o, 0);
	xdr_put_opaque(&o, l->handle, l->handle_len);
	uint32_t n = o.len - 4u;
	rec[0] = (uint8_t)(0x80u | (n >> 24));
	rec[1] = (uint8_t)(n >> 16);
	rec[2] = (uint8_t)(n >> 8);
	rec[3] = (uint8_t)n;
	bool sent = vxi_intr_send(l->conn, rec, o.len); /* lost if the client doesn't take it: one-way, no retry */
	trace_note("VXI #%u link %lu: device_intr_srq %s", num(l->conn), (unsigned long)l->id, sent ? "sent" : "DROPPED");
}

static void create_intr_chan(vxi_conn_t *c, xdr_in_t *in)
{
	uint32_t ip = xdr_u32(in), port = xdr_u32(in), prog = xdr_u32(in), vers = xdr_u32(in), family = xdr_u32(in);
	if (in->err) {
		reply_status(c, GARBAGE_ARGS);
		return;
	}
	uint32_t err = (c->intr != INTR_NONE) ? ERR_CHANNEL_EXISTS :                        /* B.6.89 */
	               ((family != DEVICE_TCP) || (prog != INTR_PROG) || (vers != VXI_VERS)) /* B.6.85-B.6.88, no UDP */
	                   ? ERR_NOT_SUPPORTED : (!port || (port > 0xFFFFu) || !ip) ? ERR_NO_CHANNEL : ERR_NONE;
	trace_note("VXI #%u create_intr_chan %lu.%lu.%lu.%lu:%lu%s", num(c), (unsigned long)(ip >> 24),
	           (unsigned long)((ip >> 16) & 0xFFu), (unsigned long)((ip >> 8) & 0xFFu), (unsigned long)(ip & 0xFFu),
	           (unsigned long)port, (family == DEVICE_TCP) ? "" : " (UDP)");
	if (err) {
		trace_note("VXI #%u interrupt channel: error %lu", num(c), (unsigned long)err);
		reply_result(c, err, 0, 0);
		return;
	}
	if (c->peer && (ip != c->peer)) { /* not a way to open connections to other hosts; also a multi-homed client */
		trace_note("VXI #%u interrupt channel: to the client's own address instead", num(c));
		ip = c->peer;
	}
	c->intr = INTR_CONNECTING; /* first: the shim may report a connection made at once from inside vxi_intr_open() */
	c->io_deadline = board_millis() + INTR_CONNECT_MS;
	c->stage = ST_WAIT_INTR;
	if (!vxi_intr_open(c, ip, (uint16_t)port) && (c->intr == INTR_CONNECTING)) {
		trace_note("VXI #%u interrupt channel: no connection to spare", num(c));
		c->intr = INTR_NONE;
		reply_result(c, ERR_NO_CHANNEL, 0, 0);
	}
}

void vxi_intr_result(vxi_conn_t *c, bool up)
{
	if (c->intr != INTR_CONNECTING) { /* a channel lost later: destroy_intr_chan will answer 6 */
		if (!up && (c->intr == INTR_UP))
			trace_note("VXI #%u interrupt channel lost", num(c));
		if (!up)
			c->intr = INTR_NONE;
		return;
	}
	trace_note("VXI #%u interrupt channel %s", num(c), up ? "up" : "FAILED to connect");
	c->intr = up ? INTR_UP : INTR_NONE;
	if (c->stage == ST_WAIT_INTR)
		reply_result(c, up ? ERR_NONE : ERR_NO_CHANNEL, 0, 0); /* B.6.82, B.6.83 */
	/* no event here for an SRQ already true: VXI-11.2 B.4.15 allows only the edge and the enable */
}

static void enable_srq(vxi_conn_t *c, xdr_in_t *in)
{
	link_t *l = find_link(xdr_u32(in));
	bool on = xdr_u32(in) != 0;
	uint32_t n;
	const uint8_t *h = xdr_opaque(in, &n, HANDLE_MAX);
	if (in->err) {
		reply_status(c, GARBAGE_ARGS);
		return;
	}
	if (!l || (l->conn != c)) { /* B.6.94; locks don't matter (B.6.95) */
		reply_result(c, ERR_INVALID_LINK, 0, 0);
		return;
	}
	bool was_on = l->srq_on;
	trace_note("VXI #%u link %lu: SRQ %s, handle %lu bytes", num(c), (unsigned long)l->id, on ? "enabled" : "disabled",
	           (unsigned long)n);
	l->srq_on = on;
	memcpy(l->handle, h, n);
	l->handle_len = (uint8_t)n;
	reply_result(c, ERR_NONE, 0, 0);
	/* SRQ already true (VXI-11.2 B.4.14); while s_srq is still false, srq_task() is about to report the edge */
	if (on && !was_on && (c->intr == INTR_UP) && s_srq && gpib_srq())
		send_srq(l);
}

/* on SRQ's FALSE to TRUE edge, every enabled link with a channel hears of it (VXI-11.2 B.4.13, B.4.15); also an edge
 * a serial poll cleared between two passes (USBTMC polls as soon as it sees SRQ): RQS found while we saw it FALSE,
 * unless that poll is the one that cleared an SRQ already reported (a slow instrument drops SRQ passes before it ends) */
static void srq_task(void)
{
	bool srq = gpib_srq();
	uint32_t rqs = gpib_rqs_count();
	bool missed = !s_srq && ((rqs - s_rqs) > (s_srq_polled ? 1u : 0u));
	if ((rqs != s_rqs) || !gpib_polling())
		s_srq_polled = false;
	if (s_srq && !srq && gpib_polling())
		s_srq_polled = true;
	s_rqs = rqs;
	if ((srq && !s_srq) || missed)
		for (unsigned i = 0; i < VXI_MAX_LINKS; i++) {
			link_t *l = &s_links[i];
			if (l->used && l->srq_on && (l->conn->intr == INTR_UP))
				send_srq(l);
		}
	s_srq = srq;
}

/* --- core calls -------------------------------------------------------------------------------------- */

static void core_call(vxi_conn_t *c, xdr_in_t *in)
{
	uint32_t lid, flags, lock_tmo, io_tmo;

	switch (c->proc) {
	case CREATE_LINK:
		create_link(c, in);
		return;
	case DEVICE_WRITE: {
		lid = xdr_u32(in);
		io_tmo = xdr_u32(in);
		lock_tmo = xdr_u32(in);
		flags = xdr_u32(in);
		xdr_in_t peek = *in;
		if (!in->err && (xdr_u32(&peek) > VXI_MAX_DATA)) { /* more than maxRecvSize: error 5, nothing sent */
			link_t *l = find_link(lid);
			reply_result(c, (!l || (l->conn != c)) ? ERR_INVALID_LINK : ERR_PARAMETER, 0, 0);
			return;
		}
		c->wdata = xdr_opaque(in, &c->wlen, VXI_MAX_DATA);
		break;
	}
	case DEVICE_READ:
		lid = xdr_u32(in);
		c->rsize = xdr_u32(in);
		io_tmo = xdr_u32(in);
		lock_tmo = xdr_u32(in);
		flags = xdr_u32(in);
		c->term = (uint8_t)xdr_u32(in);
		break;
	case DEVICE_READSTB:
	case DEVICE_TRIGGER:
	case DEVICE_CLEAR:
	case DEVICE_REMOTE:
	case DEVICE_LOCAL:
		lid = xdr_u32(in);
		flags = xdr_u32(in);
		lock_tmo = xdr_u32(in);
		io_tmo = xdr_u32(in);
		break;
	case DEVICE_LOCK:
		lid = xdr_u32(in);
		flags = xdr_u32(in);
		lock_tmo = xdr_u32(in);
		io_tmo = FOREVER;
		break;
	case DEVICE_UNLOCK:
	case DESTROY_LINK: {
		link_t *l = find_link(xdr_u32(in));
		if (in->err) {
			reply_status(c, GARBAGE_ARGS);
		} else if (!l || (l->conn != c)) {
			reply_result(c, ERR_INVALID_LINK, 0, 0);
		} else if (c->proc == DESTROY_LINK) {
			trace_note("VXI #%u link %lu destroyed", num(c), (unsigned long)l->id);
			destroy_link(l);
			reply_result(c, ERR_NONE, 0, 0);
		} else {
			reply_result(c, l->locked ? ERR_NONE : ERR_NO_LOCK, 0, 0);
			l->locked = false;
		}
		return;
	}
	case DEVICE_ENABLE_SRQ:
		enable_srq(c, in);
		return;
	case DEVICE_DOCMD:
		lid = xdr_u32(in);
		flags = xdr_u32(in);
		io_tmo = xdr_u32(in);
		lock_tmo = xdr_u32(in);
		c->cmd = xdr_u32(in);
		c->norder = xdr_u32(in) != 0;
		c->dsize = xdr_u32(in);
		c->wdata = xdr_opaque(in, &c->wlen, RX_MAX);
		c->dval = 0; /* in the client's byte order (VXI-11 B.6.99, B.6.100) */
		for (uint32_t k = 0; !in->err && (c->wlen <= 4) && (k < c->wlen); k++)
			c->dval = (c->dval << 8) | c->wdata[c->norder ? k : (c->wlen - 1u - k)];
		break;
	case CREATE_INTR_CHAN:
		create_intr_chan(c, in);
		return;
	case DESTROY_INTR_CHAN: /* VXI-11 B.6.91-B.6.92 */
		trace_note("VXI #%u destroy_intr_chan%s", num(c), (c->intr == INTR_UP) ? "" : ": there is none");
		if (c->intr != INTR_NONE)
			vxi_intr_close(c);
		reply_result(c, (c->intr == INTR_UP) ? ERR_NONE : ERR_NO_CHANNEL, 0, 0);
		c->intr = INTR_NONE;
		return;
	case 0: /* NULL procedure */
		reply_empty(c);
		return;
	default:
		reply_status(c, PROC_UNAVAIL);
		return;
	}
	if (in->err) {
		reply_status(c, GARBAGE_ARGS);
		return;
	}
	if ((io_tmo >= FOREVER) && (c->proc != DEVICE_LOCK)) /* device_lock has no I/O */
		io_tmo = INFINITE_IO_MS;
	link_call(c, lid, flags, lock_tmo, io_tmo);
}

/* --- abort channel ---------------------------------------------------------------------------------- */

static void abort_call(vxi_conn_t *c, xdr_in_t *in)
{
	if (c->proc == 0) { /* NULL procedure */
		reply_empty(c);
		return;
	}
	if (c->proc != DEVICE_ABORT) {
		reply_status(c, PROC_UNAVAIL);
		return;
	}
	link_t *l = find_link(xdr_u32(in));
	if (in->err) {
		reply_status(c, GARBAGE_ARGS);
		return;
	}
	trace_note("VXI #%u device_abort link %lu", num(c), (unsigned long)(l ? l->id : 0));
	if (l) {
		vxi_conn_t *t = l->conn;
		c->cores = (c->abort_used ? c->cores : 0) | (1u << num(t));
		c->abort_used = true;
		if ((t->link == l) && (t->stage != ST_IDLE) && (t->proc != CREATE_LINK)) { /* create_link: not abortable */
			t->aborted = true;
			if (t->stage == ST_JOB)
				gpib_abort(cur_job(t)); /* vxi_task() replies once the bus let go */
			else
				reply_result(t, ERR_ABORT, 0, 0);
		}
	}
	xdr_out_t o = begin_reply(c->tx, TX_MAX, c->xid, ACCEPT_SUCCESS, true);
	xdr_put_u32(&o, l ? ERR_NONE : ERR_INVALID_LINK);
	end_reply(c, &o);
}

/* --- portmapper ------------------------------------------------------------------------------------- */

static uint32_t getport(xdr_in_t *in)
{
	uint32_t prog = xdr_u32(in), vers = xdr_u32(in), prot = xdr_u32(in);
	(void)xdr_u32(in); /* port: ignored */
	if (prog == PMAP_PROG)
		return ((vers == PMAP_VERS) && ((prot == IPPROTO_TCP) || (prot == IPPROTO_UDP))) ? VXI_PORTMAP_PORT : 0;
	if ((vers != VXI_VERS) || (prot != IPPROTO_TCP))
		return 0;
	return (prog == CORE_PROG) ? VXI_CORE_PORT : (prog == ABORT_PROG) ? VXI_ABORT_PORT : 0;
}

/* PMAPPROC_DUMP's list (rpcinfo -p) */
static void put_dump(xdr_out_t *o)
{
	static const uint32_t map[][4] = {
		{ PMAP_PROG, PMAP_VERS, IPPROTO_TCP, VXI_PORTMAP_PORT }, { PMAP_PROG, PMAP_VERS, IPPROTO_UDP, VXI_PORTMAP_PORT },
		{ CORE_PROG, VXI_VERS, IPPROTO_TCP, VXI_CORE_PORT },     { ABORT_PROG, VXI_VERS, IPPROTO_TCP, VXI_ABORT_PORT },
	};
	for (unsigned i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
		xdr_put_u32(o, 1); /* an entry follows */
		for (unsigned k = 0; k < 4; k++)
			xdr_put_u32(o, map[i][k]);
	}
	xdr_put_u32(o, 0);
}

/* --- calls ------------------------------------------------------------------------------------------ */

typedef struct {
	uint32_t xid, rpcvers, prog, vers, proc;
} call_t;

/* false: not an RPC call at all */
static bool parse_call(xdr_in_t *in, call_t *k)
{
	uint32_t n;

	k->xid = xdr_u32(in);
	if (xdr_u32(in) != RPC_CALL)
		return false;
	k->rpcvers = xdr_u32(in);
	k->prog = xdr_u32(in);
	k->vers = xdr_u32(in);
	k->proc = xdr_u32(in);
	(void)xdr_u32(in); /* credential and verifier: accepted whatever they are */
	(void)xdr_opaque(in, &n, AUTH_MAX);
	(void)xdr_u32(in);
	(void)xdr_opaque(in, &n, AUTH_MAX);
	return !in->err;
}

static void denied(xdr_out_t *o, uint32_t xid)
{
	xdr_put_u32(o, xid);
	xdr_put_u32(o, RPC_REPLY);
	xdr_put_u32(o, MSG_DENIED);
	xdr_put_u32(o, RPC_MISMATCH);
	xdr_put_u32(o, 2);
	xdr_put_u32(o, 2);
}

static void serve(vxi_conn_t *c)
{
	static const uint32_t progs[] = { [VXI_CH_PORTMAP] = PMAP_PROG, [VXI_CH_CORE] = CORE_PROG, [VXI_CH_ABORT] = ABORT_PROG };
	xdr_in_t in = { .p = c->rx, .len = c->rx_len };
	call_t k;

	if (!parse_call(&in, &k)) {
		fail(c, "not an RPC call");
		return;
	}
	c->xid = k.xid;
	c->proc = k.proc;
	if (k.rpcvers != 2) {
		xdr_out_t o = { .p = c->tx, .max = TX_MAX };
		xdr_put_u32(&o, 0);
		denied(&o, k.xid);
		end_reply(c, &o);
	} else if (k.prog != progs[c->ch]) {
		reply_status(c, PROG_UNAVAIL);
	} else if (k.vers != ((c->ch == VXI_CH_PORTMAP) ? PMAP_VERS : VXI_VERS)) {
		reply_status(c, PROG_MISMATCH);
	} else if (c->ch == VXI_CH_CORE) {
		core_call(c, &in);
	} else if (c->ch == VXI_CH_ABORT) {
		abort_call(c, &in);
	} else if ((k.proc == PMAP_NULL) || (k.proc == PMAP_GETPORT) || (k.proc == PMAP_DUMP)) {
		uint32_t port = (k.proc == PMAP_GETPORT) ? getport(&in) : 0;
		if (in.err) {
			reply_status(c, GARBAGE_ARGS);
			return;
		}
		xdr_out_t o = begin_reply(c->tx, TX_MAX, c->xid, ACCEPT_SUCCESS, true);
		if (k.proc == PMAP_GETPORT)
			xdr_put_u32(&o, port);
		else if (k.proc == PMAP_DUMP)
			put_dump(&o);
		end_reply(c, &o);
	} else {
		reply_status(c, PROC_UNAVAIL);
	}
}

uint32_t vxi_udp(const uint8_t *req, uint32_t len, uint8_t *resp, uint32_t max)
{
	xdr_in_t in = { .p = req, .len = len };
	call_t k;

	if (!parse_call(&in, &k))
		return 0;
	if (k.rpcvers != 2) {
		xdr_out_t o = { .p = resp, .max = max };
		denied(&o, k.xid);
		return o.err ? 0 : o.len;
	}
	uint32_t stat = (k.prog != PMAP_PROG) ? PROG_UNAVAIL : (k.vers != PMAP_VERS) ? PROG_MISMATCH :
	                ((k.proc != PMAP_NULL) && (k.proc != PMAP_GETPORT) && (k.proc != PMAP_DUMP)) ? PROC_UNAVAIL :
	                ACCEPT_SUCCESS;
	uint32_t port = ((stat == ACCEPT_SUCCESS) && (k.proc == PMAP_GETPORT)) ? getport(&in) : 0;
	if (in.err)
		stat = GARBAGE_ARGS;
	xdr_out_t o = begin_reply(resp, max, k.xid, stat, false);
	if (stat == PROG_MISMATCH) {
		xdr_put_u32(&o, PMAP_VERS);
		xdr_put_u32(&o, PMAP_VERS);
	} else if ((stat == ACCEPT_SUCCESS) && (k.proc == PMAP_GETPORT)) {
		xdr_put_u32(&o, port);
	} else if ((stat == ACCEPT_SUCCESS) && (k.proc == PMAP_DUMP)) {
		put_dump(&o);
	}
	return o.err ? 0 : o.len;
}

/* --- GPIB jobs -------------------------------------------------------------------------------------- */

static bool start_job(vxi_conn_t *c)
{
	gpib_job_t *j = cur_job(c);
	uint32_t left = (c->io_forever || expired(c->io_deadline)) ? 0 : (c->io_deadline - board_millis());

	*j = (gpib_job_t){ .addr = c->link->addr, .timeout_ms = left };
	if (!c->io_forever && !j->timeout_ms)
		j->timeout_ms = 1;
	bool intf = c->link->intf; /* interface links: no addressing (VXI-11.2 B.4.2, B.4.4, B.4.6, B.4.8) */
	switch (c->proc) {
	case DEVICE_WRITE: /* interface: SEND DATA BYTES */
		j->op = intf ? GPIB_OP_TALK_ONLY : GPIB_OP_WRITE;
		j->buf = (uint8_t *)(uintptr_t)c->wdata;
		j->len = (uint16_t)c->wlen;
		j->flags = !(c->flags & FLAG_END) ? 0 : intf ? GPIB_EOI : (GPIB_EOI | GPIB_END);
		break;
	case DEVICE_READ: /* interface: RECEIVE RESPONSE MESSAGE */
		j->op = intf ? GPIB_OP_LISTEN_ONLY : GPIB_OP_READ;
		j->buf = &c->tx[READ_DATA_OFS];
		j->len = (uint16_t)((c->rsize < VXI_MAX_DATA) ? c->rsize : VXI_MAX_DATA);
		j->flags = (c->flags & FLAG_TERMCHRSET) ? GPIB_TERM : 0;
		j->term = c->term;
		break;
	case DEVICE_READSTB:
		j->op = GPIB_OP_SPOLL;
		j->buf = &c->stb;
		break;
	case DEVICE_TRIGGER: /* interface: to the instruments already addressed */
		j->op = intf ? GPIB_OP_GET_LISTENERS : GPIB_OP_GET;
		break;
	case DEVICE_CLEAR: /* interface: all instruments */
		j->op = intf ? GPIB_OP_DCL : GPIB_OP_SDC;
		break;
	case DEVICE_REMOTE: /* VXI-11.2 B.4.9: SET RWLS */
		j->op = GPIB_OP_REMOTE;
		s_ren = true;
		break;
	case DEVICE_LOCAL:
		j->op = GPIB_OP_GTL;
		break;
	default: /* DEVICE_DOCMD: send command, ATN, IFC */
		j->op = (c->cmd == CMD_SEND) ? GPIB_OP_COMMAND : (c->cmd == CMD_ATN) ? GPIB_OP_ATN : GPIB_OP_IFC;
		j->buf = (uint8_t *)(uintptr_t)c->wdata;
		j->len = (uint16_t)((c->cmd == CMD_SEND) ? c->wlen : (c->cmd == CMD_ATN) ? (c->dval != 0) : 0);
		break;
	}
	if (c->proc != DEVICE_REMOTE) /* remote's job sets REN itself, after 100 ms false (IEEE 488.2 16.2.11.1) */
		gpib_ren(s_ren);
	if (c->proc == DEVICE_READSTB)
		return gpib_submit_priority(j);
	if (!gpib_submit(j, GPIB_OWNER_VXI))
		return false;
	s_bus = c;
	board_led_busy(true);
	return true;
}

static void job_done(vxi_conn_t *c)
{
	gpib_job_t *j = cur_job(c);
	uint32_t err = (j->status == GPIB_OK) ? ERR_NONE : (j->status == GPIB_TIMEOUT) ? ERR_IO_TIMEOUT :
	               (j->status == GPIB_ABORTED) ? ERR_ABORT : ERR_IO;
	uint32_t reason = 0;

	if (c->proc != DEVICE_READSTB) {
		s_bus = NULL;
		board_led_busy(false);
		/* SDC, GET, GTL and REN send no UNT: an interface link's raw addressing survives them, and so does its hold */
		link_t *was = s_holder;
		bool keep = was && was->intf && !c->link->intf && gpib_raw_addressed();
		s_holder = !gpib_holds_bus(GPIB_OWNER_VXI) ? NULL : keep ? was : c->link;
		if (s_holder && c->link->intf && !gpib_raw_addressed()) { /* docmd ATN: a device link's message is still open */
			s_holder = was;
			if (!was) /* its link went meanwhile */
				gpib_abort(j);
		}
		if (was && was->end_after) {
			was->end_after = false;
			end_message(was); /* only if it still holds: gpib_abort of the finished job unaddresses */
		}
	}
	if (c->io_expired && (err == ERR_ABORT))
		err = ERR_IO_TIMEOUT;
	if (c->aborted)
		err = ERR_ABORT;
	if (c->proc == DEVICE_READ) {
		if (j->done == c->rsize)
			reason |= REASON_REQCNT;
		if (j->end && (j->flags & GPIB_TERM) && j->done && (j->buf[j->done - 1] == j->term))
			reason |= REASON_CHR;
		if (j->end && j->eoi)
			reason |= REASON_END;
	}
	if (c->proc == DEVICE_READSTB && err)
		c->stb = 0;
	reply_result(c, err, j->done, reason);
}

/* the next connection waiting for the bus, round robin. Calls are serialised, messages are not: one left open holds off
 * the other front ends only, and a link that wants its instrument to itself locks it (VXI-11 B.2.4, B.4.2) */
static void grant_bus(void)
{
	if (s_bus || s_hold)
		return;
	for (unsigned k = 0; k < VXI_MAX_CONNS; k++) {
		vxi_conn_t *c = &s_conns[(s_rr + k) % VXI_MAX_CONNS];
		if (c->used && (c->stage == ST_WAIT_BUS)) {
			if (start_job(c)) {
				c->stage = ST_JOB;
				s_rr = (uint8_t)((s_rr + k + 1) % VXI_MAX_CONNS);
			}
			return;
		}
	}
}

/* --- connections ------------------------------------------------------------------------------------ */

static void pump(vxi_conn_t *c)
{
	if (c->ready && (c->stage == ST_IDLE) && !c->tx_len && !c->failed)
		serve(c);
}

void vxi_init(void)
{
	memset(s_conns, 0, sizeof(s_conns));
	memset(s_links, 0, sizeof(s_links));
	s_bus = NULL;
	s_holder = NULL;
	s_hold = false;
	s_srq = false;
	s_srq_polled = false;
	s_rqs = gpib_rqs_count();
	s_ren = true;
}

void vxi_hold_bus(bool hold)
{
	if (hold != s_hold)
		trace_note("VXI: bus %s", hold ? "held for the instrument search" : "free");
	s_hold = hold;
}

vxi_conn_t *vxi_open(vxi_channel_t ch)
{
	for (unsigned i = 0; i < VXI_MAX_CONNS; i++) {
		vxi_conn_t *c = &s_conns[i];
		if (!c->used) {
			memset(c, 0, sizeof(*c));
			c->used = true;
			c->ch = (uint8_t)ch;
			trace_note("VXI #%u %s connection", num(c), s_chan[ch]);
			return c;
		}
	}
	trace_note("VXI %s connection refused: all %u in use", s_chan[ch], VXI_MAX_CONNS);
	return NULL;
}

void vxi_set_peer(vxi_conn_t *c, uint32_t ip)
{
	c->peer = ip;
	if (c->ch != VXI_CH_ABORT)
		return;
	/* whose abort channel it is shows only in device_abort's link: until then, any core connection of this client */
	for (unsigned i = 0; i < VXI_MAX_CONNS; i++) {
		const vxi_conn_t *o = &s_conns[i];
		if (o->used && (o->ch == VXI_CH_CORE) && o->linked && (o->peer == ip))
			c->cores |= 1u << i;
	}
}

/* the abort channel goes with its core connection (B.4.5) */
static void close_aborts(const vxi_conn_t *core)
{
	uint32_t bit = 1u << num(core);
	for (unsigned i = 0; i < VXI_MAX_CONNS; i++) {
		vxi_conn_t *a = &s_conns[i];
		if (!a->used || (a->ch != VXI_CH_ABORT) || !(a->cores & bit))
			continue;
		a->cores &= ~bit;
		if (!a->cores)
			fail(a, "its core connection closed");
	}
}

/* a record too big for rx: only a device_write is read on (its data discarded, then error 5), anything else is
 * garbage */
static bool oversized_write(const vxi_conn_t *c)
{
	xdr_in_t in = { .p = c->rx, .len = c->rx_len };
	call_t k;
	return parse_call(&in, &k) && (c->ch == VXI_CH_CORE) && (k.rpcvers == 2) && (k.prog == CORE_PROG) &&
	       (k.vers == VXI_VERS) && (k.proc == DEVICE_WRITE);
}

uint32_t vxi_rx(vxi_conn_t *c, const uint8_t *data, uint32_t len)
{
	uint32_t used = 0;

	while ((used < len) && !c->ready && !c->failed) {
		if (c->nmark < 4) {
			c->mark[c->nmark++] = data[used++];
			if (c->nmark == 4) {
				uint32_t v = ((uint32_t)c->mark[0] << 24) | ((uint32_t)c->mark[1] << 16) |
				             ((uint32_t)c->mark[2] << 8) | c->mark[3];
				c->frag_last = (v >> 31) != 0;
				c->frag_left = v & 0x7FFFFFFFu;
				if (c->frag_left > DISCARD_MAX) /* not RPC (an HTTP "GET " reads as 1.2 GB) */
					fail(c, "record too large");
			}
		} else {
			uint32_t n = len - used, keep = RX_MAX - c->rx_len;
			if (n > c->frag_left)
				n = c->frag_left;
			if (keep > n)
				keep = n;
			memcpy(&c->rx[c->rx_len], &data[used], keep);
			c->rx_len += keep;
			if ((keep < n) && !c->overflow) {
				c->overflow = true;
				if (!oversized_write(c))
					fail(c, "record too large");
			}
			c->frag_left -= n;
			used += n;
		}
		if ((c->nmark == 4) && !c->frag_left && !c->failed) {
			c->nmark = 0;
			c->ready = c->frag_last;
		}
	}
	pump(c);
	return used;
}

const uint8_t *vxi_tx(vxi_conn_t *c, uint32_t *len)
{
	*len = c->tx_len - c->tx_pos;
	return *len ? &c->tx[c->tx_pos] : NULL;
}

void vxi_tx_done(vxi_conn_t *c, uint32_t n)
{
	c->tx_pos += n;
	if (c->tx_pos >= c->tx_len) {
		c->tx_len = c->tx_pos = 0;
		pump(c);
	}
}

bool vxi_failed(const vxi_conn_t *c)
{
	return c->failed;
}

void vxi_close(vxi_conn_t *c)
{
	trace_note("VXI #%u %s closed", num(c), s_chan[c->ch]);
	if (c->stage == ST_JOB) {
		gpib_abort(cur_job(c));
		if (s_bus == c) {
			s_bus = NULL;
			board_led_busy(false);
		}
	}
	for (unsigned i = 0; i < VXI_MAX_LINKS; i++)
		if (s_links[i].used && (s_links[i].conn == c))
			destroy_link(&s_links[i]);
	if (c->intr != INTR_NONE) /* the interrupt channel goes with its core connection (B.4.5) */
		vxi_intr_close(c);
	c->intr = INTR_NONE;
	if (c->ch == VXI_CH_CORE)
		close_aborts(c);
	c->used = false;
}

void vxi_task(void)
{
	for (unsigned i = 0; i < VXI_MAX_CONNS; i++) {
		vxi_conn_t *c = &s_conns[i];
		if (!c->used)
			continue;
		switch (c->stage) {
		case ST_WAIT_LOCK:
			if (!lock_conflict(c->link)) {
				start_call(c);
			} else if (!c->lock_forever && expired(c->lock_deadline)) {
				if (c->proc == CREATE_LINK) /* no link created (B.6.7) */
					c->link->used = false;
				trace_note("VXI #%u %s: lock_timeout, error 11", num(c), proc_name(c->proc));
				reply_result(c, ERR_LOCKED, 0, 0);
			}
			break;
		case ST_WAIT_BUS:
		case ST_WAIT_PRIO:
			if (!c->io_forever && expired(c->io_deadline)) {
				trace_note("VXI #%u %s: io_timeout waiting for the bus%s, error 15", num(c), proc_name(c->proc),
				           s_hold ? " (instrument search)" : "");
				reply_result(c, ERR_IO_TIMEOUT, 0, 0);
			}
			else if ((c->stage == ST_WAIT_PRIO) && !s_hold && start_job(c))
				c->stage = ST_JOB;
			break;
		case ST_JOB:
			if (cur_job(c)->status != GPIB_PENDING) {
				job_done(c);
			} else if (!c->io_forever && !c->io_expired && expired(c->io_deadline + JOB_GRACE_MS)) {
				c->io_expired = true; /* queued behind another front end's message, or started late */
				gpib_abort(cur_job(c));
			}
			break;
		case ST_WAIT_INTR:
			if (expired(c->io_deadline)) {
				trace_note("VXI #%u interrupt channel: no answer in %u ms", num(c), INTR_CONNECT_MS);
				vxi_intr_close(c);
				c->intr = INTR_NONE;
				reply_result(c, ERR_NO_CHANNEL, 0, 0);
			}
			break;
		case ST_IDLE:
			break;
		}
		pump(c);
	}
	srq_task();
	grant_bus();
}
