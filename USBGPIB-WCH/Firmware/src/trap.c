/* The one trap entry (mtvec mode 0): interrupts dispatch by number, exceptions park for the watchdog */

#include "board.h"

/* the last exception, kept across the watchdog reset for a look over SDI */
struct {
	uint32_t cause, epc, tval;
} volatile trap_last __attribute__((section(".noinit")));

void SysTick_Handler(void);
void USBFS_IRQHandler(void);

static void fault(uint32_t cause)
{
	uint32_t epc, tval;

	__asm volatile("csrr %0, mepc" : "=r"(epc));
	__asm volatile("csrr %0, mtval" : "=r"(tval));
	trap_last.cause = cause;
	trap_last.epc = epc;
	trap_last.tval = tval;
	if (!board_wdg_ok()) /* before board_init() started the watchdog: parking would hang for good */
		NVIC_SystemReset();
	for (;;) { /* the IWDG resets in about 3 s */
	}
}

__attribute__((interrupt, aligned(4))) void trap_entry(void)
{
	uint32_t cause;

	__asm volatile("csrr %0, mcause" : "=r"(cause));
	if (!(cause & 0x80000000u))
		fault(cause);

	switch (cause & 0xFFFu) {
	case SysTick_IRQn:
		SysTick_Handler();
		break;
	case USBFS_IRQn:
		USBFS_IRQHandler();
		break;
	default: /* enabled by mistake: masking it keeps it from storming */
		NVIC_DisableIRQ((IRQn_Type)(cause & 0xFFFu));
		break;
	}
}
