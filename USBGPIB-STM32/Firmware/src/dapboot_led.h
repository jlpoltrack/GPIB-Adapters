/* Forced into dapboot's build: wraps its DFU loop's usbd_poll() (its only call) to double-blink the LED each second,
 * as LANGPIB-WCH's bootloader does; upstream dapboot leaves the LED off in DFU. No app pattern looks like it. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <libopencm3/cm3/systick.h>
#include <libopencm3/stm32/gpio.h>
#include <libopencm3/usb/usbd.h>

static inline void dapboot_poll_blink(usbd_device *dev)
{
	static uint32_t last, phase; /* SysTick free-running at AHB/8 (9 MHz), no interrupt; phase in ticks of 1 s */
	const uint32_t ms = 9000u;

	if (!(STK_CSR & STK_CSR_ENABLE)) {
		systick_set_clocksource(STK_CSR_CLKSOURCE_AHB_DIV8);
		systick_set_reload(0xFFFFFFu);
		systick_clear();
		systick_counter_enable();
		last = systick_get_value();
	}
	uint32_t now = systick_get_value();
	phase = (phase + ((last - now) & 0xFFFFFFu)) % (1000u * ms);
	last = now;
	bool on = (phase < 100u * ms) || ((phase >= 250u * ms) && (phase < 350u * ms));
	if (on)
		gpio_clear(LED_GPIO_PORT, LED_GPIO_PIN); /* LED sinks: low is on */
	else
		gpio_set(LED_GPIO_PORT, LED_GPIO_PIN);
	usbd_poll(dev);
}
#define usbd_poll(d) dapboot_poll_blink(d)
