#ifndef GPIB_LINES_H_
#define GPIB_LINES_H_

/* Where the GPIB lines sit (docs/hardware.md pin map), without gpib_pins.h's tables: board.c uses these too */

#define EOI_PORT  GPIOB
#define EOI_PIN   0
#define REN_PORT  GPIOB
#define REN_PIN   3
#define DAV_PORT  GPIOB
#define DAV_PIN   4
#define NRFD_PORT GPIOB
#define NRFD_PIN  6
#define NDAC_PORT GPIOB
#define NDAC_PIN  7
#define IFC_PORT  GPIOB
#define IFC_PIN   8
#define SRQ_PORT  GPIOB
#define SRQ_PIN   9  /* input only */
#define ATN_PORT  GPIOB
#define ATN_PIN   12 /* R5 100k pull-down: reads low with no bus (gpib_connected()) */

#define CTRL_MASK ((1u << EOI_PIN) | (1u << REN_PIN) | (1u << DAV_PIN) | (1u << NRFD_PIN) | (1u << NDAC_PIN) | \
                   (1u << IFC_PIN) | (1u << SRQ_PIN) | (1u << ATN_PIN))

#define DATA_PORT GPIOA
#define DATA_MASK 0xFFu /* PA0-PA7 */

#define GPIB_DRIVE   0x1u /* push-pull output, OUTDR 0: low */
#define GPIB_RELEASE 0x4u /* floating input: the bus terminations pull it high */

#endif /* GPIB_LINES_H_ */
