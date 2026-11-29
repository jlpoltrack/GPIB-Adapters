#ifndef GPIB_PINS_H_
#define GPIB_PINS_H_

/* GPIB line access for gpib_phy.c. The X035 has no open-drain GPIO mode (RM 8.3.1.1: output is push-pull only), so
 * each line is open-drain by mode: OUTDR stays 0, a push-pull output drives it low, a floating input releases it.
 * DIO1-8 sit on PA0-PA7 in J3's lane order (docs/hardware.md), so data goes through two 256-entry tables. */

#include <stdbool.h>
#include "ch32x035.h"
#include "gpib_lines.h"

/* DIOn -> PA bit: PA0 DIO1, PA1 DIO5, PA2 DIO2, PA3 DIO6, PA4 DIO3, PA5 DIO7, PA6 DIO4, PA7 DIO8 */
#define DIO_TO_PORT(d) ((((d) >> 0 & 1u) << 0) | (((d) >> 1 & 1u) << 2) | (((d) >> 2 & 1u) << 4) | \
                        (((d) >> 3 & 1u) << 6) | (((d) >> 4 & 1u) << 1) | (((d) >> 5 & 1u) << 3) | \
                        (((d) >> 6 & 1u) << 5) | (((d) >> 7 & 1u) << 7))
#define PORT_TO_DIO(p) ((((p) >> 0 & 1u) << 0) | (((p) >> 2 & 1u) << 1) | (((p) >> 4 & 1u) << 2) | \
                        (((p) >> 6 & 1u) << 3) | (((p) >> 1 & 1u) << 4) | (((p) >> 3 & 1u) << 5) | \
                        (((p) >> 5 & 1u) << 6) | (((p) >> 7 & 1u) << 7))

/* Port bit k set -> CFGLR nibble k = drive; GPIOA's CFGLR holds only DIO pins, so one write sets all eight */
#define PORT_SPREAD4(p) ((((p) >> 0 & 1u) << 0) | (((p) >> 1 & 1u) << 4) | (((p) >> 2 & 1u) << 8) | \
                         (((p) >> 3 & 1u) << 12) | (((p) >> 4 & 1u) << 16) | (((p) >> 5 & 1u) << 20) | \
                         (((p) >> 6 & 1u) << 24) | (((p) >> 7 & 1u) << 28))
#define DIO_TO_CFG(d)   (0x44444444u - 3u * PORT_SPREAD4(DIO_TO_PORT(d)))

#define GPIB_T4(M, i)   M(i), M((i) + 1), M((i) + 2), M((i) + 3)
#define GPIB_T16(M, i)  GPIB_T4(M, i), GPIB_T4(M, (i) + 4), GPIB_T4(M, (i) + 8), GPIB_T4(M, (i) + 12)
#define GPIB_T64(M, i)  GPIB_T16(M, i), GPIB_T16(M, (i) + 16), GPIB_T16(M, (i) + 32), GPIB_T16(M, (i) + 48)
#define GPIB_T256(M)    GPIB_T64(M, 0), GPIB_T64(M, 64), GPIB_T64(M, 128), GPIB_T64(M, 192)

static const uint32_t s_dio_to_cfg[256] = { GPIB_T256(DIO_TO_CFG) };
static const uint8_t s_port_to_dio[256] = { GPIB_T256(PORT_TO_DIO) };

/* Control lines all sit on GPIOB pins 0-15; the pin is a constant, so this folds to one read-modify-write */
static inline void gpib_line(GPIO_TypeDef *port, unsigned pin, uint32_t mode)
{
	volatile uint32_t *cfg = (pin < 8) ? &port->CFGLR : &port->CFGHR;
	unsigned sh = (pin & 7u) * 4u;
	*cfg = (*cfg & ~(0xFu << sh)) | (mode << sh);
}

static inline bool gpib_line_driven(GPIO_TypeDef *port, unsigned pin)
{
	uint32_t cfg = (pin < 8) ? port->CFGLR : port->CFGHR;
	return ((cfg >> ((pin & 7u) * 4u)) & 0x3u) != 0; /* MODE bits: 0 = input */
}

#define LINE_LOW(l)   gpib_line(l##_PORT, l##_PIN, GPIB_DRIVE)
#define LINE_HIGH(l)  gpib_line(l##_PORT, l##_PIN, GPIB_RELEASE)
#define LINE_STATE(l) (l##_PORT->INDR & (1u << l##_PIN))

#define ATN_LOW   LINE_LOW(ATN)
#define ATN_HIGH  LINE_HIGH(ATN)
#define NDAC_LOW  LINE_LOW(NDAC)
#define NDAC_HIGH LINE_HIGH(NDAC)
#define NRFD_LOW  LINE_LOW(NRFD)
#define NRFD_HIGH LINE_HIGH(NRFD)
#define DAV_LOW   LINE_LOW(DAV)
#define DAV_HIGH  LINE_HIGH(DAV)
#define EOI_LOW   LINE_LOW(EOI)
#define EOI_HIGH  LINE_HIGH(EOI)
#define REN_LOW   LINE_LOW(REN)
#define REN_HIGH  LINE_HIGH(REN)
#define IFC_LOW   LINE_LOW(IFC)
#define IFC_HIGH  LINE_HIGH(IFC)

#define DAV_STATE  LINE_STATE(DAV)
#define NDAC_STATE LINE_STATE(NDAC)
#define NRFD_STATE LINE_STATE(NRFD)
#define ATN_STATE  LINE_STATE(ATN)
#define EOI_STATE  LINE_STATE(EOI)
#define SRQ_STATE  LINE_STATE(SRQ)

/* true when ATN is released */
#define ATN_OUT_STATE (!gpib_line_driven(ATN_PORT, ATN_PIN))

/* GPIB data is negative logic: a 1 bit pulls the line low */
#define DATA_WRITE(d) (DATA_PORT->CFGLR = s_dio_to_cfg[(uint8_t)(d)])
#define DATA_RELEASE  (DATA_PORT->CFGLR = 0x44444444u)
#define DATA_READ     (s_port_to_dio[(uint8_t)~DATA_PORT->INDR])

/* All released but REN (driven low, as on the other boards, until phy_init() sets it). OUTDR goes to 0 first, so
 * no mode can drive a line high; no pulls: the bus terminates, and ATN needs R5 alone to read low with no bus. */
static inline void gpib_pins_init(void)
{
	RCC->APB2PCENR |= RCC_IOPAEN | RCC_IOPBEN;

	DATA_PORT->BCR = DATA_MASK;
	GPIOB->BCR = CTRL_MASK;
	DATA_RELEASE;
	EOI_HIGH;
	DAV_HIGH;
	NRFD_HIGH;
	NDAC_HIGH;
	IFC_HIGH;
	ATN_HIGH;
	gpib_line(SRQ_PORT, SRQ_PIN, GPIB_RELEASE);
	REN_LOW;
}

#endif /* GPIB_PINS_H_ */
