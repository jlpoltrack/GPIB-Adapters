#include <string.h>
#include "vxi11.h"
#include "vxi11_lwip.h"
#include "lwip/tcp.h"
#include "lwip/udp.h"

/* Input stays in the pbuf chain until vxi_rx() takes it, and the window opens only as it does (tcp_recved), so a
 * client waiting on a GPIB reply is held off by TCP rather than by buffering here. */
typedef struct {
	struct tcp_pcb *pcb;
	vxi_conn_t     *vc;
	struct pbuf    *in;
} conn_t;

static conn_t          s_conns[VXI_MAX_CONNS];
static struct udp_pcb *s_udp;

static void conn_free(conn_t *k)
{
	if (k->in)
		pbuf_free(k->in);
	vxi_close(k->vc);
	*k = (conn_t){ 0 };
}

/* ERR_ABRT if it had to abort: a callback must then return that to lwIP */
static err_t conn_drop(conn_t *k)
{
	struct tcp_pcb *pcb = k->pcb;
	err_t ret = ERR_OK;

	tcp_arg(pcb, NULL);
	tcp_recv(pcb, NULL);
	tcp_sent(pcb, NULL);
	tcp_err(pcb, NULL);
	tcp_poll(pcb, NULL, 0);
	if (tcp_close(pcb) != ERR_OK) {
		tcp_abort(pcb);
		ret = ERR_ABRT;
	}
	conn_free(k);
	return ret;
}

static err_t service(conn_t *k)
{
	while (k->in) {
		uint16_t len = k->in->len;
		if (!len) { /* an empty pbuf in the chain */
			struct pbuf *next = k->in->next;
			if (next)
				pbuf_ref(next);
			pbuf_free(k->in);
			k->in = next;
			continue;
		}
		uint32_t used = vxi_rx(k->vc, k->in->payload, len);
		if (used) {
			k->in = pbuf_free_header(k->in, (u16_t)used);
			tcp_recved(k->pcb, (u16_t)used);
		}
		if (used < len)
			break;
	}

	uint32_t len;
	const uint8_t *p;
	bool wrote = false;
	while ((p = vxi_tx(k->vc, &len)) != NULL) {
		u16_t room = tcp_sndbuf(k->pcb);
		uint32_t n = (len < room) ? len : room;
		if (!n || (tcp_write(k->pcb, p, (u16_t)n, TCP_WRITE_FLAG_COPY) != ERR_OK))
			break;
		vxi_tx_done(k->vc, n);
		wrote = true;
	}
	if (wrote)
		tcp_output(k->pcb);

	if (vxi_failed(k->vc))
		return conn_drop(k);
	return ERR_OK;
}

static err_t on_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
	conn_t *k = arg;
	(void)pcb;

	if (!k) {
		if (p)
			pbuf_free(p);
		return ERR_OK;
	}
	if (!p || (err != ERR_OK)) { /* closed by the client */
		if (p)
			pbuf_free(p);
		return conn_drop(k);
	}
	if (k->in)
		pbuf_cat(k->in, p);
	else
		k->in = p;
	return service(k);
}

static err_t on_sent(void *arg, struct tcp_pcb *pcb, u16_t len)
{
	(void)pcb;
	(void)len;
	return arg ? service(arg) : ERR_OK;
}

static err_t on_poll(void *arg, struct tcp_pcb *pcb)
{
	(void)pcb;
	return arg ? service(arg) : ERR_OK;
}

/* lwIP has freed the pcb already */
static void on_err(void *arg, err_t err)
{
	(void)err;
	if (arg)
		conn_free(arg);
}

static err_t on_accept(void *arg, struct tcp_pcb *pcb, err_t err)
{
	if ((err != ERR_OK) || !pcb)
		return ERR_VAL;
	conn_t *k = NULL;
	for (int i = 0; !k && (i < VXI_MAX_CONNS); i++)
		if (!s_conns[i].pcb)
			k = &s_conns[i];
	vxi_conn_t *vc = k ? vxi_open((vxi_channel_t)(uintptr_t)arg) : NULL;
	if (!vc) {
		tcp_abort(pcb);
		return ERR_ABRT;
	}
	*k = (conn_t){ .pcb = pcb, .vc = vc };
	tcp_arg(pcb, k);
	tcp_recv(pcb, on_recv);
	tcp_sent(pcb, on_sent);
	tcp_err(pcb, on_err);
	tcp_poll(pcb, on_poll, 2);
	tcp_nagle_disable(pcb); /* replies are small and a client waits for each */
	/* a vanished client's links, locks and bus hold are freed (VXI-11 Rec. B.4.3) after ~45 s, not lwIP's 2 h 11 */
	ip_set_option(pcb, SOF_KEEPALIVE);
	pcb->keep_idle = 30000;
	pcb->keep_intvl = 5000;
	pcb->keep_cnt = 3;
	vxi_set_peer(vc, lwip_ntohl(ip4_addr_get_u32(ip_2_ip4(&pcb->remote_ip))));
	return ERR_OK;
}

static void listen_on(uint16_t port, vxi_channel_t ch)
{
	struct tcp_pcb *pcb = tcp_new_ip_type(IPADDR_TYPE_V4);
	if (!pcb || (tcp_bind(pcb, IP4_ADDR_ANY, port) != ERR_OK))
		return;
	pcb = tcp_listen_with_backlog(pcb, 2);
	tcp_arg(pcb, (void *)(uintptr_t)ch);
	tcp_accept(pcb, on_accept);
}

/* Portmapper GETPORT over UDP: VISA finders and lxi discover broadcast it */
static void on_udp(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *addr, u16_t port)
{
	static uint8_t req[1024], resp[256];
	(void)arg;

	u16_t n = pbuf_copy_partial(p, req, sizeof(req), 0);
	pbuf_free(p);
	uint32_t m = vxi_udp(req, n, resp, sizeof(resp));
	if (!m)
		return;
	struct pbuf *q = pbuf_alloc(PBUF_TRANSPORT, (u16_t)m, PBUF_RAM);
	if (!q)
		return;
	memcpy(q->payload, resp, m);
	udp_sendto(pcb, q, addr, port);
	pbuf_free(q);
}

/* --- interrupt channels: one outgoing connection per core connection that asked (create_intr_chan) ---------- */

typedef struct {
	vxi_conn_t     *vc;
	struct tcp_pcb *pcb;
	bool            up;
} intr_t;

static intr_t s_intr[VXI_MAX_CONNS];

static intr_t *intr_of(const vxi_conn_t *vc)
{
	for (int i = 0; i < VXI_MAX_CONNS; i++)
		if (s_intr[i].pcb && (s_intr[i].vc == vc))
			return &s_intr[i];
	return NULL;
}

/* ERR_ABRT if it had to abort */
static err_t intr_drop(intr_t *k)
{
	struct tcp_pcb *pcb = k->pcb;
	err_t ret = ERR_OK;

	tcp_arg(pcb, NULL);
	tcp_recv(pcb, NULL);
	tcp_err(pcb, NULL);
	*k = (intr_t){ 0 };
	if (tcp_close(pcb) != ERR_OK) {
		tcp_abort(pcb);
		ret = ERR_ABRT;
	}
	return ret;
}

static err_t intr_connected(void *arg, struct tcp_pcb *pcb, err_t err)
{
	intr_t *k = arg;
	(void)err; /* always ERR_OK: failures come through intr_err */
	if (!k)
		return ERR_OK;
	tcp_nagle_disable(pcb);
	ip_set_option(pcb, SOF_KEEPALIVE);
	k->up = true;
	vxi_intr_result(k->vc, true);
	return ERR_OK;
}

/* one-way calls get no replies: anything the client sends is dropped; its close ends the channel */
static err_t intr_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
	intr_t *k = arg;
	if (p && (err == ERR_OK)) {
		tcp_recved(pcb, p->tot_len);
		pbuf_free(p);
		return ERR_OK;
	}
	if (p)
		pbuf_free(p);
	if (!k)
		return ERR_OK;
	vxi_conn_t *vc = k->vc;
	err_t ret = intr_drop(k);
	vxi_intr_result(vc, false);
	return ret;
}

/* lwIP has freed the pcb already: a refused or timed-out connect, or a reset */
static void intr_err(void *arg, err_t err)
{
	intr_t *k = arg;
	(void)err;
	if (!k)
		return;
	vxi_conn_t *vc = k->vc;
	*k = (intr_t){ 0 };
	vxi_intr_result(vc, false);
}

bool vxi_intr_open(vxi_conn_t *vc, uint32_t ip, uint16_t port)
{
	intr_t *k = NULL;
	for (int i = 0; !k && (i < VXI_MAX_CONNS); i++)
		if (!s_intr[i].pcb)
			k = &s_intr[i];
	struct tcp_pcb *pcb = k ? tcp_new_ip_type(IPADDR_TYPE_V4) : NULL;
	if (!pcb)
		return false;
	ip_addr_t a;
	IP_ADDR4(&a, (u8_t)(ip >> 24), (u8_t)(ip >> 16), (u8_t)(ip >> 8), (u8_t)ip);
	*k = (intr_t){ .vc = vc, .pcb = pcb };
	tcp_arg(pcb, k);
	tcp_recv(pcb, intr_recv);
	tcp_err(pcb, intr_err);
	if (tcp_connect(pcb, &a, port, intr_connected) != ERR_OK) {
		intr_drop(k); /* still CLOSED: tcp_close frees it */
		return false;
	}
	return true;
}

bool vxi_intr_send(vxi_conn_t *vc, const uint8_t *rec, uint32_t len)
{
	intr_t *k = intr_of(vc);
	if (!k || !k->up || (tcp_sndbuf(k->pcb) < len) ||
	    (tcp_write(k->pcb, rec, (u16_t)len, TCP_WRITE_FLAG_COPY) != ERR_OK))
		return false;
	tcp_output(k->pcb);
	return true;
}

void vxi_intr_close(vxi_conn_t *vc)
{
	intr_t *k = intr_of(vc);
	if (k)
		intr_drop(k);
}

/* --- set-up ------------------------------------------------------------------------------------------ */

void vxi11_lwip_init(void)
{
	vxi_init();
	listen_on(VXI_PORTMAP_PORT, VXI_CH_PORTMAP);
	listen_on(VXI_CORE_PORT, VXI_CH_CORE);
	listen_on(VXI_ABORT_PORT, VXI_CH_ABORT);
	s_udp = udp_new_ip_type(IPADDR_TYPE_V4);
	if (s_udp && (udp_bind(s_udp, IP4_ADDR_ANY, VXI_PORTMAP_PORT) == ERR_OK))
		udp_recv(s_udp, on_udp, NULL);
}

void vxi11_lwip_task(void)
{
	vxi_task();
	for (int i = 0; i < VXI_MAX_CONNS; i++)
		if (s_conns[i].pcb)
			service(&s_conns[i]);
}
