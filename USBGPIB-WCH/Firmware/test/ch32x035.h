/* Host stand-in for WCH's ch32x035.h: just what src/gpib_pins.h touches, as plain memory (test_pins.c) */
#ifndef __CH32X035_H
#define __CH32X035_H

#include <stdint.h>

typedef struct {
	volatile uint32_t CFGLR, CFGHR, INDR, OUTDR, BSHR, BCR, LCKR, CFGXR, BSXR;
} GPIO_TypeDef;

typedef struct {
	volatile uint32_t APB2PCENR;
} RCC_TypeDef;

extern GPIO_TypeDef mock_gpioa, mock_gpiob;
extern RCC_TypeDef mock_rcc;

#define GPIOA (&mock_gpioa)
#define GPIOB (&mock_gpiob)
#define RCC   (&mock_rcc)

#define RCC_IOPAEN 0x00000004u
#define RCC_IOPBEN 0x00000008u

#endif
