#ifndef NETFINDER_H_
#define NETFINDER_H_

/* Prologix NetFinder discovery (UDP 3040), so Prologix's NetFinder and nfcli list the adapter. Discovery only
 * (owner, 2026-12-07): the settings change (and the flash, reboot and MAC commands) gets no reply; '++net', '!net'
 * and the web page change the settings.
 * Request: 0x5A, IDENTIFY (0), sequence (u16 BE), target MAC (all FF: everyone), 2 pad bytes.
 * Reply, broadcast to the sender's port: 0x5A, IDENTIFY_REPLY (1), the sequence, our MAC, 2 pad, then uptime
 * (days u16 BE, hours, minutes, seconds), mode (1: application), alert (0), 0 DHCP / 1 static, IP, netmask,
 * gateway, application / bootloader / hardware version (4 bytes each, as an IP address) and a 32-byte name. */

#include <stdint.h>
#include "netcfg.h"

#define NETFINDER_PORT      3040
#define NETFINDER_REPLY_LEN 76

/* the reply to req (NETFINDER_REPLY_LEN bytes into resp), or 0: not an identify request for us */
uint32_t netfinder_reply(const uint8_t *req, uint32_t len, const netcfg_status_t *st, uint32_t uptime_s,
                         uint8_t resp[NETFINDER_REPLY_LEN]);

#endif /* NETFINDER_H_ */
