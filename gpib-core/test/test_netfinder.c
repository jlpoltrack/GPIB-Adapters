/* Host tests for NetFinder discovery (make test): the reply's layout, matching nfcli's struct formats */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "netfinder.h"

static const netcfg_status_t s_st = {
	.ip = { 192, 168, 1, 50 }, .mask = { 255, 255, 255, 0 }, .gw = { 192, 168, 1, 1 },
	.mac = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 }, .hostname = "langpib-4455", .dhcp = true,
};

static uint32_t ask(const uint8_t *mac, uint8_t cmd, uint32_t len, uint8_t *resp)
{
	uint8_t req[16] = { 0x5A, cmd, 0xBE, 0xEF };
	memcpy(&req[4], mac, 6);
	return netfinder_reply(req, len, &s_st, 2u * 86400u + 3u * 3600u + 4u * 60u + 5u, resp);
}

static void test_identify(void)
{
	static const uint8_t all[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
	static const uint8_t head[12] = { 0x5A, 1, 0xBE, 0xEF, 0x02, 0x11, 0x22, 0x33, 0x44, 0x55, 0, 0 };
	static const uint8_t body[44] = {
		0, 2, 3, 4, 5,                         /* uptime 2 days 3:04:05 */
		1, 0, 0,                               /* application, no alert, DHCP */
		192, 168, 1, 50, 255, 255, 255, 0, 192, 168, 1, 1,
		1, 23, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0,   /* APP_FW_VERSION "1.23.4" (Makefile), bootloader, hardware */
	};
	uint8_t r[NETFINDER_REPLY_LEN];

	assert(ask(all, 0, 12, r) == 76);
	assert(!memcmp(r, head, 12));
	assert(!memcmp(&r[12], body, 32));
	assert(!memcmp(&r[44], "langpib-4455\0", 13));
	assert(ask(s_st.mac, 0, 12, r) == 76); /* addressed to us */
}

static void test_ignored(void)
{
	static const uint8_t other[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x56 };
	static const uint8_t all[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
	uint8_t r[NETFINDER_REPLY_LEN];

	assert(!ask(other, 0, 12, r));   /* another adapter */
	assert(!ask(all, 0, 11, r));     /* short */
	assert(!ask(s_st.mac, 2, 16, r)); /* ASSIGNMENT: discovery only */
	assert(!ask(s_st.mac, 12, 16, r)); /* REBOOT */
	assert(!ask(all, 1, 12, r));     /* another adapter's reply */
	uint8_t bad[12] = { 0x5B, 0 };
	memcpy(&bad[4], all, 6);
	assert(!netfinder_reply(bad, 12, &s_st, 0, r));
}

static void test_static_name(void)
{
	netcfg_status_t st = s_st;
	static const uint8_t req[12] = { 0x5A, 0, 0, 1, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
	uint8_t r[NETFINDER_REPLY_LEN];

	st.dhcp = false;
	st.hostname = "a-very-long-hostname-that-is-longer-than-32";
	assert(netfinder_reply(req, 12, &st, 59, r) == 76);
	assert((r[16] == 59) && (r[19] == 1)); /* seconds, static */
	assert((r[44 + 30] == 'o') && !r[44 + 31]); /* cut to 31 and terminated */
}

int main(void)
{
	test_identify();
	test_ignored();
	test_static_name();
	printf("netfinder: all tests passed\n");
	return 0;
}
