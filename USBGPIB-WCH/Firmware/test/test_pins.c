/* The board's GPIB pin layer (src/gpib_pins.h) on a mock GPIO, against the pin map in docs/hardware.md: each macro
 * moves only its own pin, lines are driven only by mode (OUTDR stays 0), and DIO bytes survive the lane order. */

#include <assert.h>
#include <stdio.h>
#include "gpib_pins.h"

GPIO_TypeDef mock_gpioa, mock_gpiob;
RCC_TypeDef mock_rcc;

/* docs/hardware.md, written out independently of gpib_pins.h */
static const unsigned dio_pa[8] = { 0, 2, 4, 6, 1, 3, 5, 7 }; /* DIO1..DIO8 -> PAn */
enum { P_EOI = 0, P_REN = 3, P_DAV = 4, P_NRFD = 6, P_NDAC = 7, P_IFC = 8, P_SRQ = 9, P_ATN = 12 };

#define SENTINEL 0x88888888u /* pull-up inputs: what the pins the GPIB code must not touch hold */

static unsigned nibble(const GPIO_TypeDef *p, unsigned pin)
{
	uint32_t r = (pin < 8) ? p->CFGLR : (pin < 16) ? p->CFGHR : p->CFGXR;
	return (r >> ((pin & 7u) * 4u)) & 0xFu;
}

/* the levels the pins read: driven ones low, the rest high unless ext pulls them low */
static void settle(uint32_t ext_low_a, uint32_t ext_low_b)
{
	uint32_t low_a = ext_low_a, low_b = ext_low_b;
	for (unsigned pin = 0; pin < 24; pin++) {
		if (nibble(&mock_gpioa, pin) & 3u)
			low_a |= 1u << pin;
		if (nibble(&mock_gpiob, pin) & 3u)
			low_b |= 1u << pin;
	}
	mock_gpioa.INDR = ~low_a & 0xFFFFFFu;
	mock_gpiob.INDR = ~low_b & 0xFFFFFFu;
}

/* every GPIOB nibble as expected: ctrl pins as given, all others still SENTINEL */
static void check_ctrl(unsigned driven_pin_mask)
{
	static const unsigned ctrl[] = { P_EOI, P_REN, P_DAV, P_NRFD, P_NDAC, P_IFC, P_SRQ, P_ATN };
	for (unsigned pin = 0; pin < 24; pin++) {
		unsigned want = 0x8u, n = nibble(&mock_gpiob, pin);
		for (unsigned i = 0; i < sizeof(ctrl) / sizeof(ctrl[0]); i++)
			if (ctrl[i] == pin)
				want = (driven_pin_mask & (1u << pin)) ? 0x1u : 0x4u;
		if (n != want) {
			fprintf(stderr, "PB%u: mode 0x%x, want 0x%x\n", pin, n, want);
			assert(0);
		}
	}
}

static void test_init(void)
{
	mock_gpioa = (GPIO_TypeDef){ .CFGLR = SENTINEL, .CFGHR = SENTINEL, .CFGXR = SENTINEL };
	mock_gpiob = (GPIO_TypeDef){ .CFGLR = SENTINEL, .CFGHR = SENTINEL, .CFGXR = SENTINEL };
	gpib_pins_init();

	assert(mock_rcc.APB2PCENR & RCC_IOPAEN);
	assert(mock_rcc.APB2PCENR & RCC_IOPBEN);
	assert(mock_gpioa.CFGLR == 0x44444444u); /* all DIO released */
	assert((mock_gpioa.CFGHR == SENTINEL) && (mock_gpioa.CFGXR == SENTINEL));
	check_ctrl(1u << P_REN);                 /* REN asserted, the rest released */
	/* OUTDR cleared for every GPIB pin, and nothing ever sets an output bit */
	assert(mock_gpioa.BCR == 0xFFu);
	assert(mock_gpiob.BCR == ((1u << P_EOI) | (1u << P_REN) | (1u << P_DAV) | (1u << P_NRFD) | (1u << P_NDAC) |
	                          (1u << P_IFC) | (1u << P_SRQ) | (1u << P_ATN)));
	assert(!mock_gpioa.BSHR && !mock_gpioa.BSXR && !mock_gpiob.BSHR && !mock_gpiob.BSXR);
}

static void test_ctrl_lines(void)
{
	unsigned base = 1u << P_REN;

#define LINE(name, pin)                                                                                       \
	do {                                                                                                  \
		name##_LOW;                                                                                   \
		check_ctrl(base | (1u << (pin)));                                                             \
		settle(0, 0);                                                                                 \
		assert(!(mock_gpiob.INDR & (1u << (pin))));                                                   \
		name##_HIGH;                                                                                  \
		check_ctrl(base & ~(1u << (pin)));                                                            \
		settle(0, 0);                                                                                 \
		assert(mock_gpiob.INDR & (1u << (pin)));                                                      \
		if ((pin) == P_REN)                                                                           \
			REN_LOW;                                                                              \
	} while (0)

	LINE(ATN, P_ATN);
	LINE(NDAC, P_NDAC);
	LINE(NRFD, P_NRFD);
	LINE(DAV, P_DAV);
	LINE(EOI, P_EOI);
	LINE(IFC, P_IFC);
	LINE(REN, P_REN);
	check_ctrl(base);

	/* ATN_OUT_STATE: true when released */
	assert(ATN_OUT_STATE);
	ATN_LOW;
	assert(!ATN_OUT_STATE);
	ATN_HIGH;
	assert(ATN_OUT_STATE);

	/* the STATE macros read their own pin: each line pulled low by "the bus" in turn */
	static const struct { unsigned pin; int idx; } rd[] = {
		{ P_DAV, 0 }, { P_NDAC, 1 }, { P_NRFD, 2 }, { P_ATN, 3 }, { P_EOI, 4 }, { P_SRQ, 5 },
	};
	for (unsigned i = 0; i < sizeof(rd) / sizeof(rd[0]); i++) {
		settle(0, 1u << rd[i].pin);
		uint32_t s[6] = { DAV_STATE, NDAC_STATE, NRFD_STATE, ATN_STATE, EOI_STATE, SRQ_STATE };
		for (int k = 0; k < 6; k++)
			assert((s[k] == 0) == (k == rd[i].idx));
	}
	assert(!mock_gpiob.BSHR && !mock_gpiob.BSXR);
}

static void test_data(void)
{
	for (unsigned d = 0; d < 256; d++) {
		DATA_WRITE(d);
		for (unsigned n = 0; n < 8; n++) /* negative logic: a 1 drives DIO(n+1) low */
			assert(nibble(&mock_gpioa, dio_pa[n]) == ((d >> n & 1u) ? 0x1u : 0x4u));
		settle(0, 0);
		assert(DATA_READ == d);

		/* reading what another talker drives, with ours released */
		DATA_RELEASE;
		assert(mock_gpioa.CFGLR == 0x44444444u);
		uint32_t low = 0;
		for (unsigned n = 0; n < 8; n++)
			if (d >> n & 1u)
				low |= 1u << dio_pa[n];
		settle(low, 0);
		assert(DATA_READ == d);
	}
	assert(!mock_gpioa.BSHR && !mock_gpioa.BSXR);
	assert((mock_gpioa.CFGHR == SENTINEL) && (mock_gpioa.CFGXR == SENTINEL));
}

int main(void)
{
	test_init();
	test_ctrl_lines();
	test_data();
	printf("test_pins: ok\n");
	return 0;
}
