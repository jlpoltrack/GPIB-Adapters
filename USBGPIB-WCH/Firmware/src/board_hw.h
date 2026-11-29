#ifndef BOARD_HW_H_
#define BOARD_HW_H_

/* USBGPIB-WCH (CH32X035G8U6) specifics behind gpib-core's board.h */

#include "ch32x035.h"

/* Settings log: the last two 256-byte pages of the 62 KB flash (ch32x035_app.ld), one record each. The X035 programs
 * and erases only whole fast pages (RM 20.2.1); an erased word reads 0xFFFFFFFF (RM 20.4.6). */
#define BOARD_FLASH_PAGE_SIZE 256u

/* D2 from PC3 through 1k to GND: high = on */
#define LED_PORT GPIOC
#define LED_PIN  3

#define LED(on) (LED_PORT->BSHR = (on) ? (1u << LED_PIN) : (1u << (LED_PIN + 16)))

static inline void board_watchdog_feed(void) { IWDG->CTLR = 0xAAAAu; }
bool board_wdg_ok(void); /* the IWDG runs (board_init() started it) */

/* mstatus.MIE */
static inline void board_irq_enable(void) { __asm volatile("csrsi mstatus, 8" ::: "memory"); }
static inline void board_irq_disable(void) { __asm volatile("csrci mstatus, 8" ::: "memory"); }

/* 4-bit CFGxR field for pins 0-23: 0x1 push-pull output, 0x4 floating input, 0x8 pull-up/down input (OUTDR picks) */
static inline void board_pin_cfg(GPIO_TypeDef *port, unsigned pin, uint32_t mode)
{
	volatile uint32_t *cfg = (pin < 8) ? &port->CFGLR : (pin < 16) ? &port->CFGHR : &port->CFGXR;
	unsigned sh = (pin & 7u) * 4u;
	*cfg = (*cfg & ~(0xFu << sh)) | (mode << sh);
}

#endif /* BOARD_HW_H_ */
