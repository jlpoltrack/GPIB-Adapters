/* USBGPIB-STM32 main loop: instrument start-up, then USB (USBTMC + Prologix CDC) and GPIB from one loop */

#include "board.h"
#include "settings.h"
#include "instr.h"
#include "gpib_bus.h"
#include "usbtmc.h"
#include "prologix.h"
#include "trace.h"
#include "tusb.h"
#include "dapboot_crc.h" /* generated: DAPBOOT_CRC and DAPBOOT_LEN of dapboot.bin (Makefile) */
#include <string.h>

extern const uint8_t dapboot_image[], dapboot_image_end[]; /* src/dapboot_image.c */

static volatile bool s_dfu_detach;
static uint32_t s_dfu_detach_at;

/* DFU_DETACH on the DFU runtime interface; the jump waits until the request's status stage is out */
void tud_dfu_runtime_reboot_to_dfu_cb(void)
{
	s_dfu_detach_at = board_millis() + 50;
	s_dfu_detach = true;
}

/* a DFU_DETACH: into dapboot. SW1 is not read here: only dapboot samples it, at reset (hold it while plugging in) */
static void check_bootloader_entry(void)
{
	board_watchdog_feed();
	if (s_dfu_detach && ((int32_t)(board_millis() - s_dfu_detach_at) >= 0))
		board_enter_bootloader();
}

static uint32_t crc32(const uint8_t *p, unsigned len)
{
	uint32_t c = 0xFFFFFFFFu;

	while (len--) {
		c ^= *p++;
		for (int k = 0; k < 8; k++)
			c = (c >> 1) ^ (0xEDB88320u & -(c & 1u));
	}
	return ~c;
}

/* Rewrites the bootloader pages that differ from the embedded dapboot.bin, so a DFU update of the app carries a new
 * dapboot along. A power loss during the rewrite (~60 ms a page, all 8 pages ~0.5 s) leaves a board only SWD revives.
 * DAPBOOT_CRC/LEN sit in this code, which the download writes before the image: a download cut short in the image
 * can't match, so a half-old copy is never written. */
static void bootloader_update(void)
{
	const uint8_t *flash = (const uint8_t *)FLASH_BASE;
	unsigned len = dapboot_image_end - dapboot_image;

	if (memcmp(flash, dapboot_image, len) == 0)
		return;
	if ((len != ((DAPBOOT_LEN + 1u) & ~1u)) || (crc32(dapboot_image, DAPBOOT_LEN) != DAPBOOT_CRC))
		return;
	for (unsigned off = (len - 1) & ~(BOARD_FLASH_PAGE_SIZE - 1);; off -= BOARD_FLASH_PAGE_SIZE) {
		unsigned n = len - off < BOARD_FLASH_PAGE_SIZE ? len - off : BOARD_FLASH_PAGE_SIZE;
		board_watchdog_feed();
		if (memcmp(flash + off, dapboot_image + off, n) != 0) { /* page 0, the vector table, goes last */
			board_flash_erase(flash + off);
			board_flash_write(flash + off, dapboot_image + off, n);
		}
		if (off == 0)
			break;
	}
	board_watchdog_feed();
}

int main(void)
{
	board_init();
	bootloader_update();
	settings_init();
	trace_init();
	instr_init();
	gpib_init();

	/* no 16 MHz crystal: USB can't run on the HSI, so say so on the LED and stay here */
	if (!board_hse_ok()) {
		board_led_mode(LED_NO_CLOCK);
		for (;;)
			check_bootloader_entry();
	}

#ifdef BENCH_NO_BUS /* make BENCH=1: USB comes up with no instrument, for a board without J2 */
	board_led_mode(LED_ON);
#else
	if (!instr_startup(check_bootloader_entry)) { /* bus unplugged while searching: start over */
		board_delay_ms(500);
		board_reset();
	}
#endif

	board_usb_connect();
	tusb_rhport_init_t const dev_init = { .role = TUSB_ROLE_DEVICE, .speed = TUSB_SPEED_FULL };
	tusb_init(0, &dev_init);

	for (;;) {
		board_watchdog_feed();
		tud_task();
		usbtmc_task();
		prologix_task();
		gpib_task();
		trace_task();
		check_bootloader_entry();

#ifndef BENCH_NO_BUS
		if (gpib_unplugged()) { /* unplugged for 5 ms, not a glitch: detach from USB and reset; it reconnects once plugged in again */
			board_led_mode(LED_OFF);
			board_usb_disconnect();
			board_delay_ms(500);
			board_reset();
		}
#endif

		settings_task();
	}
}

uint32_t tusb_time_millis_api(void)
{
	return board_millis();
}

void USB_HP_CAN1_TX_IRQHandler(void)
{
	tud_int_handler(0);
}

void USB_LP_CAN1_RX0_IRQHandler(void)
{
	tud_int_handler(0);
}
