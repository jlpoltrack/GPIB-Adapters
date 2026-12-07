/* USBGPIB-WCH main loop: instrument start-up, then USB (USBTMC + Prologix CDC) and GPIB from one loop.
 * No RTOS; USB and SysTick are the only interrupts. */

#include "board.h"
#include "settings.h"
#include "instr.h"
#include "gpib_bus.h"
#include "usbtmc.h"
#include "prologix.h"
#include "trace.h"
#include "tusb.h"

static volatile bool s_dfu_detach;
static uint32_t s_dfu_detach_at;

/* DFU_DETACH on the DFU runtime interface; the reset waits until the request's status stage is out */
void tud_dfu_runtime_reboot_to_dfu_cb(void)
{
	s_dfu_detach_at = board_millis() + 50;
	s_dfu_detach = true;
}

/* a DFU_DETACH: into WCH's ROM ISP. the J2 jumper is not read here: it only works at power-up (D+ high) */
static void check_bootloader_entry(void)
{
	board_watchdog_feed();
	if (s_dfu_detach && ((int32_t)(board_millis() - s_dfu_detach_at) >= 0))
		board_enter_bootloader();
}

int main(void)
{
	board_init();
	settings_init();
	trace_init();
	instr_init();
	gpib_init();

#ifdef BENCH_NO_BUS /* make BENCH=1: USB comes up with no instrument */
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

void USBFS_IRQHandler(void)
{
	tud_int_handler(0);
}
