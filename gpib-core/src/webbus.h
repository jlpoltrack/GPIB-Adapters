#ifndef WEBBUS_H_
#define WEBBUS_H_

/* The web page's bus tools: a scan for listeners (each asked *IDN? if wanted) and one write or query, run as
 * GPIB_OWNER_WEB jobs while the main loop goes on. One action at a time; its result stays until the next starts. */

#include <stdbool.h>
#include <stdint.h>

#define WEBBUS_ID_MAX    64
#define WEBBUS_REPLY_MAX 512
#define WEBBUS_CMD_MAX   200

enum { WB_OK, WB_NOT_READY, WB_BUSY, WB_NO_LISTENER, WB_TIMEOUT, WB_FAILED };

typedef struct {
	bool    scan, idn, read; /* scan (with *IDN?), or a write (read: then a read) */
	uint8_t status;          /* WB_* */
	uint16_t addr;           /* write or query (gpib_bus.h: may hold a secondary address) */
	char    cmd[WEBBUS_CMD_MAX + 2]; /* as sent, with its LF */
	uint8_t ndev;
	struct {
		uint8_t addr, status; /* status: of its *IDN? */
		char    id[WEBBUS_ID_MAX + 1];
	} dev[30];
	uint16_t reply_len;
	char     reply[WEBBUS_REPLY_MAX + 1]; /* NUL added; may hold NULs of its own */
} webbus_result_t;

bool webbus_scan(bool idn);                                /* false while an action runs */
bool webbus_send(uint16_t addr, const char *cmd, bool read); /* cmd goes with LF and EOI; false while an action runs */
bool webbus_run(void);                                     /* from the main loop: true once the action has ended */
void webbus_cancel(void);                                  /* the asker went: ends it as WB_FAILED */
const webbus_result_t *webbus_result(void);

#endif /* WEBBUS_H_ */
