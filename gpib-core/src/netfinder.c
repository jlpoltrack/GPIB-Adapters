#include <string.h>
#include "netfinder.h"
#include "app_config.h"

#ifndef APP_FW_VERSION
#define APP_FW_VERSION "0.0.0" /* as the web page shows with no version (http.c) */
#endif

#define NF_MAGIC         0x5A
#define NF_IDENTIFY       0
#define NF_IDENTIFY_REPLY 1
#define NF_HEADER_LEN     12

/* "X.Y.Z" as X.Y.Z.0 */
static void version_bytes(const char *s, uint8_t v[4])
{
	memset(v, 0, 4);
	for (int i = 0; (i < 4) && *s; i++) {
		unsigned n = 0;
		while ((*s >= '0') && (*s <= '9'))
			n = n * 10 + (unsigned)(*s++ - '0');
		v[i] = (uint8_t)n;
		if (*s != '.')
			break;
		s++;
	}
}

uint32_t netfinder_reply(const uint8_t *req, uint32_t len, const netcfg_status_t *st, uint32_t uptime_s,
                         uint8_t resp[NETFINDER_REPLY_LEN])
{
	static const uint8_t all[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

	if ((len < NF_HEADER_LEN) || (req[0] != NF_MAGIC) || (req[1] != NF_IDENTIFY) ||
	    (memcmp(&req[4], all, 6) && memcmp(&req[4], st->mac, 6)))
		return 0;

	uint8_t *p = resp;
	memset(resp, 0, NETFINDER_REPLY_LEN);
	*p++ = NF_MAGIC;
	*p++ = NF_IDENTIFY_REPLY;
	*p++ = req[2];
	*p++ = req[3];
	memcpy(p, st->mac, 6);
	p += 6 + 2;
	uint32_t days = uptime_s / 86400u;
	*p++ = (uint8_t)(days >> 8);
	*p++ = (uint8_t)days;
	*p++ = (uint8_t)(uptime_s / 3600u % 24u);
	*p++ = (uint8_t)(uptime_s / 60u % 60u);
	*p++ = (uint8_t)(uptime_s % 60u);
	*p++ = 1; /* application mode */
	*p++ = 0; /* no alert */
	*p++ = st->dhcp ? 0 : 1;
	memcpy(p, st->ip, 4);
	memcpy(p + 4, st->mask, 4);
	memcpy(p + 8, st->gw, 4);
	p += 12;
	version_bytes(APP_FW_VERSION, p);
	p += 4 + 4 + 4; /* bootloader and hardware versions stay 0.0.0.0 */
	if (st->hostname)
		strncpy((char *)p, st->hostname, 31);
	return NETFINDER_REPLY_LEN;
}
