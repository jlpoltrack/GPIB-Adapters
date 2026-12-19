#ifndef VXI11_H_
#define VXI11_H_

/* VXI-11 server (portmapper, core, abort and interrupt channels) as a transport-independent protocol layer. The
 * network shim (lwIP on the target, POSIX sockets on the host) opens a connection per accepted TCP socket, feeds it
 * bytes with vxi_rx() and sends what vxi_tx() returns. Calls that wait for the GPIB bus reply later, from vxi_task(). */

#include <stdint.h>
#include <stdbool.h>

#define VXI_PORTMAP_PORT 111
#define VXI_CORE_PORT    9010
#define VXI_ABORT_PORT   9011

#define VXI_MAX_CONNS 6    /* TCP connections over all three channels */
#define VXI_MAX_LINKS 16   /* VXI-11.2 B.4: at least 14 */
#define VXI_MAX_DATA  1024 /* maxRecvSize, and the most one device_read returns */

typedef enum { VXI_CH_PORTMAP, VXI_CH_CORE, VXI_CH_ABORT } vxi_channel_t;
typedef struct vxi_conn vxi_conn_t;

void vxi_init(void);
vxi_conn_t *vxi_open(vxi_channel_t ch);  /* NULL when all connections are in use: refuse the socket */
void vxi_set_peer(vxi_conn_t *c, uint32_t ip); /* the client's address (host order), right after vxi_open():
                                                  its interrupt channel goes there, whatever address
                                                  create_intr_chan names, and it ties an abort connection to
                                                  the client's core connections */
uint32_t vxi_rx(vxi_conn_t *c, const uint8_t *data, uint32_t len); /* bytes taken; the rest waits for a reply */
const uint8_t *vxi_tx(vxi_conn_t *c, uint32_t *len);                /* reply bytes to send, or NULL */
void vxi_tx_done(vxi_conn_t *c, uint32_t n);                         /* n of them were sent */
bool vxi_failed(const vxi_conn_t *c);    /* garbage on the stream, or an abort channel whose core connection closed:
                                            close the socket (then vxi_close()); check it after vxi_task() too */
void vxi_close(vxi_conn_t *c);           /* socket gone: destroys its links, aborts its GPIB job */
void vxi_task(void);                     /* from the main loop */
void vxi_hold_bus(bool hold); /* true while the board's instrument search uses the bus: calls wait (io_timeout
                                  runs), nothing is submitted, and inst0 can't be linked yet */

/* Portmapper over UDP: one datagram in, the reply out. Returns the reply length, 0 for none. */
uint32_t vxi_udp(const uint8_t *req, uint32_t len, uint8_t *resp, uint32_t max);

/* Interrupt channel (create_intr_chan): an outgoing TCP connection per core connection, carrying one-way
 * device_intr_srq calls. The shim implements the three below and reports with vxi_intr_result(). */
bool vxi_intr_open(vxi_conn_t *c, uint32_t ip, uint16_t port); /* ip host-order; false: can't even try (then no
                                                                    vxi_intr_result() or vxi_intr_close() for it) */
bool vxi_intr_send(vxi_conn_t *c, const uint8_t *rec, uint32_t len); /* one record; false: dropped */
void vxi_intr_close(vxi_conn_t *c); /* no vxi_intr_result() for it */
void vxi_intr_result(vxi_conn_t *c, bool up); /* connected (true), or failed to / lost the connection (false) */

#endif /* VXI11_H_ */
