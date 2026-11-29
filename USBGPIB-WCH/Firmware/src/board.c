#include <string.h>
#include "board.h"
#include "settings.h"
#include "gpib_phy.h"
#include "gpib_lines.h"

#define FLASH_KEY1 0x45670123u
#define FLASH_KEY2 0xCDEF89ABu

uint32_t SystemCoreClock = 8000000u; /* reset: HSI 48 MHz / 6 */

static volatile uint32_t s_millis;

static const struct { uint16_t on_ms, period_ms; } s_led_patterns[] = {
	[LED_OFF]       = { 0, 0 },
	[LED_ON]        = { 1, 0 },
	[LED_NO_BUS]    = { 250, 500 },
	[LED_NO_DEVICE] = { 1000, 1100 },
	[LED_NO_CLOCK]  = { 50, 100 },
};
static volatile led_mode_t s_led_mode;
static volatile bool       s_led_busy;
static volatile uint32_t   s_led_pulse_end;
static volatile uint32_t   s_led_error_end;

#define LED_ERROR_MS 1000u

static bool led_state(void)
{
	uint16_t on = s_led_patterns[s_led_mode].on_ms, period = s_led_patterns[s_led_mode].period_ms;

	if (s_led_busy || ((int32_t)(s_led_pulse_end - s_millis) > 0))
		return false;
	if ((int32_t)(s_led_error_end - s_millis) > 0)
		return (s_millis % 100u) < 50u;
	return period ? ((s_millis % period) < on) : (on != 0);
}

void SysTick_Handler(void)
{
	SysTick->SR = 0;
	s_millis++;
	LED(led_state());
}

void board_led_mode(led_mode_t mode)
{
	s_led_mode = mode;
	LED(led_state());
}

void board_led_busy(bool busy)
{
	s_led_busy = busy;
	LED(led_state());
}

void board_led_pulse(uint32_t ms)
{
	s_led_pulse_end = s_millis + ms;
	LED(led_state());
}

void board_led_error(void)
{
	s_led_error_end = s_millis + LED_ERROR_MS;
}

uint32_t board_millis(void)
{
	return s_millis;
}

/* SysTick counts HCLK up from 0 to CMP and restarts (1 ms): measure the elapsed counts across wraps */
static uint32_t systick_now(void)
{
	return ((volatile uint32_t *)&SysTick->CNT)[0];
}

void board_delay_us(uint32_t us)
{
	uint32_t left = us * (SystemCoreClock / 1000000u);
	uint32_t period = SystemCoreClock / 1000u, last = systick_now();

	for (;;) {
		uint32_t now = systick_now();
		uint32_t gone = (now >= last) ? (now - last) : (now + period - last);
		if (gone >= left)
			return;
		left -= gone;
		last = now;
	}
}

void board_delay_ms(uint32_t ms)
{
	while (ms--) {
		board_delay_us(1000);
		board_watchdog_feed();
	}
}

/* No crystal on the X035: the 48 MHz HSI clocks everything, USB included */
bool board_hse_ok(void)
{
	return true;
}

/* HCLK = HSI 48 MHz (WCH's SetSysClockTo48_HSI): flash wait states first, then the AHB divider to 1 */
static void clock_init(void)
{
	RCC->CTLR |= RCC_HSION;
	FLASH->ACTLR = (FLASH->ACTLR & ~(uint32_t)FLASH_ACTLR_LATENCY) | FLASH_ACTLR_LATENCY_2;
	RCC->CFGR0 = (RCC->CFGR0 & ~RCC_HPRE) | RCC_HPRE_DIV1;
	SystemCoreClock = 48000000u;
}

/* HSI / 1024 (about 47 kHz) / 64, 2500 counts: about 3.4 s. Paused while a debugger halts the core (DBGMCU_CR, CSR
 * 0x7C0); a system reset stops it (RM 5.2.1), so the ROM bootloader runs without it. */
static bool s_wdg_ok;

static void watchdog_start(void)
{
	__asm volatile("csrs 0x7C0, %0" ::"r"(1u << 8)); /* IWDG_STOP */
	IWDG->CTLR = 0x5555u;
	IWDG->PSCR = 4u;
	IWDG->RLDR = 2500u - 1u;
	IWDG->CTLR = 0xCCCCu;
	board_watchdog_feed();
	s_wdg_ok = true;
}

bool board_wdg_ok(void)
{
	return s_wdg_ok;
}

/* Pins the G8U6 doesn't bond out: pull-up inputs, as WCH's GPIO_IPD_Unused() for this package */
#define UNBONDED_A 0x00FFFF00u /* PA8-PA23 */
#define UNBONDED_B 0x00FFE004u /* PB2, PB13-PB23 */
#define UNBONDED_C 0x001033F6u /* PC1, PC2, PC4-PC9, PC12, PC13, PC20 */
/* Bonded but unused (PB1/PB5, PB10, PB11, PC0, PC14/PC15 with the CC Rd): analog, no current either way */
#define SPARE_B    0x00000C22u
#define SPARE_C    0x0000C001u
#define USED_C     ((1u << LED_PIN) | (0xFu << 16)) /* LED, USB D-/D+ (PC16/17), SDI (PC18/19) */

_Static_assert(!(UNBONDED_A & DATA_MASK), "unused-pin mask covers a DIO pin");
_Static_assert(!((UNBONDED_B | SPARE_B) & CTRL_MASK), "unused-pin mask covers a GPIB control pin");
_Static_assert(!(UNBONDED_B & SPARE_B) && !(UNBONDED_C & SPARE_C), "a pin in both unused-pin masks");
_Static_assert(!((UNBONDED_C | SPARE_C) & USED_C), "unused-pin mask covers the LED, USB or SDI");

static void pins_mode(GPIO_TypeDef *port, uint32_t mask, uint32_t mode)
{
	for (unsigned pin = 0; pin < 24; pin++)
		if (mask & (1u << pin))
			board_pin_cfg(port, pin, mode);
}

static void unused_pins(void)
{
	GPIOA->BSHR = UNBONDED_A & 0xFFFFu;
	GPIOA->BSXR = UNBONDED_A >> 16;
	GPIOB->BSHR = UNBONDED_B & 0xFFFFu;
	GPIOB->BSXR = UNBONDED_B >> 16;
	GPIOC->BSHR = UNBONDED_C & 0xFFFFu;
	GPIOC->BSXR = UNBONDED_C >> 16;
	pins_mode(GPIOA, UNBONDED_A, 0x8u);
	pins_mode(GPIOB, UNBONDED_B, 0x8u);
	pins_mode(GPIOC, UNBONDED_C, 0x8u);
	pins_mode(GPIOB, SPARE_B, 0x0u);
	pins_mode(GPIOC, SPARE_C, 0x0u);
}

/* The ROM may leave BOOT_MODE set after an update; cleared, a later software reset (++rst) comes back here */
static void boot_mode_clear(void)
{
	if (!(FLASH->STATR & FLASH_STATR_BOOT_MODE))
		return;
	FLASH->KEYR = FLASH_KEY1;
	FLASH->KEYR = FLASH_KEY2;
	FLASH->BOOT_MODEKEYR = FLASH_KEY1;
	FLASH->BOOT_MODEKEYR = FLASH_KEY2;
	FLASH->STATR &= ~(uint32_t)FLASH_STATR_BOOT_MODE;
	FLASH->STATR |= FLASH_STATR_BOOT_LOCK; /* the boot area locked again (RM 20.3.4) */
	FLASH->CTLR |= FLASH_CTLR_LOCK;
}

void board_init(void)
{
	clock_init();
	boot_mode_clear();

	RCC->APB2PCENR |= RCC_AFIOEN | RCC_IOPAEN | RCC_IOPBEN | RCC_IOPCEN;
	unused_pins();
	board_led_mode(LED_OFF);
	board_pin_cfg(LED_PORT, LED_PIN, 0x1u);

	/* 1 ms tick from HCLK, counting up to CMP and back to 0 */
	SysTick->CTLR = 0;
	SysTick->CMP = SystemCoreClock / 1000u - 1u;
	SysTick->CNT = 0;
	SysTick->SR = 0;
	SysTick->CTLR = (1u << 5) | (1u << 3) | (1u << 2) | (1u << 1) | (1u << 0); /* INIT STRE STCLK STIE STE */
	NVIC_EnableIRQ(SysTick_IRQn);
	board_irq_enable();

	watchdog_start();
}

void board_get_uid_hex(char *buf)
{
	static const char hex[] = "0123456789ABCDEF";
	const volatile uint32_t *uid = (const volatile uint32_t *)0x1FFFF7E8u; /* ESIG_UNIID1-3 (RM 19.2) */

	for (int w = 0; w < 3; w++) {
		uint32_t v = uid[w];
		for (int i = 0; i < 4; i++, v >>= 8) {
			buf[8 * w + 2 * i]     = hex[(v >> 4) & 0xFu];
			buf[8 * w + 2 * i + 1] = hex[v & 0xFu];
		}
	}
	buf[BOARD_SERIAL_LEN] = '\0';
}

/* Fast page mode (RM 20.4.4-20.4.6), the X035's only program mode: 256-byte erase, 256-byte program through the
 * buffer. Interrupts stay off meanwhile (about 4 ms); USB NAKs on its own (INT_BUSY). */
static void flash_wait(void)
{
	while (FLASH->STATR & FLASH_STATR_BSY) {
	}
	FLASH->STATR = FLASH_STATR_EOP;
}

static void flash_unlock(void)
{
	FLASH->KEYR = FLASH_KEY1;
	FLASH->KEYR = FLASH_KEY2;
	FLASH->MODEKEYR = FLASH_KEY1;
	FLASH->MODEKEYR = FLASH_KEY2;
	flash_wait();
}

static void flash_lock(void)
{
	FLASH->CTLR = (FLASH->CTLR & ~(FLASH_CTLR_FTER | FLASH_CTLR_FTPG)) | FLASH_CTLR_FLOCK | FLASH_CTLR_LOCK;
}

void board_flash_erase(const void *page)
{
	board_irq_disable();
	flash_unlock();
	FLASH->CTLR |= FLASH_CTLR_FTER;
	FLASH->ADDR = (uint32_t)(uintptr_t)page;
	FLASH->CTLR |= FLASH_CTLR_STRT;
	flash_wait();
	flash_lock();
	board_irq_enable();
}

/* Each touched page is programmed whole: what it holds now, with src laid over it (dst lies in erased flash) */
void board_flash_write(const void *dst, const void *src, unsigned len)
{
	uint32_t addr = (uint32_t)(uintptr_t)dst, end = addr + len;
	const uint8_t *s = src;

	while (addr < end) {
		uint32_t page = addr & ~(BOARD_FLASH_PAGE_SIZE - 1u), off = addr - page;
		uint32_t n = ((end - addr) < (BOARD_FLASH_PAGE_SIZE - off)) ? (end - addr) : (BOARD_FLASH_PAGE_SIZE - off);
		uint32_t buf[BOARD_FLASH_PAGE_SIZE / 4];

		memcpy(buf, (const void *)(uintptr_t)page, sizeof(buf));
		memcpy((uint8_t *)buf + off, s, n);

		board_irq_disable();
		flash_unlock();
		FLASH->CTLR |= FLASH_CTLR_FTPG;
		FLASH->CTLR |= FLASH_CTLR_BUFRST;
		flash_wait();
		for (unsigned i = 0; i < BOARD_FLASH_PAGE_SIZE / 4; i++) {
			((volatile uint32_t *)(uintptr_t)page)[i] = buf[i];
			FLASH->CTLR |= FLASH_CTLR_BUFLOAD;
			flash_wait();
		}
		FLASH->ADDR = page;
		FLASH->CTLR |= FLASH_CTLR_STRT;
		flash_wait();
		flash_lock();
		board_irq_enable();

		addr += n;
		s += n;
	}
}

/* No UART on this board: the bus trace (++trace) is dropped */
void board_trace_init(void)
{
}

bool board_trace_putc(uint8_t c)
{
	(void)c;
	return true;
}

/* PFIC system reset (CFGR, KEY3 | SYSRESET), WCH's NVIC_SystemReset() */
static void __attribute__((noreturn)) system_reset(void)
{
	board_irq_disable();
	NVIC_SystemReset();
	for (;;) {
	}
}

void board_reset(void)
{
	settings_flush();
	system_reset();
}

/* The ROM's serial ISP drives PA2 (DIO2) push-pull high and reads PA3 (DIO6): IFC first so no device is addressed
 * (we are system controller), then every GPIB pin a floating input with OUTDR 0 */
static void gpib_release_for_rom(void)
{
	phy_ifc();
	DATA_PORT->BCR = DATA_MASK;
	DATA_PORT->CFGLR = 0x44444444u;
	GPIOB->BCR = CTRL_MASK;
	for (unsigned pin = 0; pin < 16; pin++)
		if (CTRL_MASK & (1u << pin))
			board_pin_cfg(GPIOB, pin, GPIB_RELEASE);
}

/* WCH's ROM USB/UART ISP: BOOT_MODE set, then a software reset starts the boot area (RM 20.3.4 and 20.3.10) */
void board_enter_bootloader(void)
{
	settings_flush();
	gpib_release_for_rom();
	board_usb_disconnect();
	board_led_mode(LED_OFF);
	board_delay_ms(500); /* let the host register the detach before the ROM enumerates */
	board_irq_disable();
	FLASH->KEYR = FLASH_KEY1;
	FLASH->KEYR = FLASH_KEY2;
	FLASH->BOOT_MODEKEYR = FLASH_KEY1;
	FLASH->BOOT_MODEKEYR = FLASH_KEY2;
	FLASH->STATR |= FLASH_STATR_BOOT_MODE;
	FLASH->CTLR |= FLASH_CTLR_LOCK;
	system_reset();
}
