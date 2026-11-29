#ifndef TUSB_CONFIG_H_
#define TUSB_CONFIG_H_

/* TinyUSB's WCH USBFS driver doesn't know the X035 (its register map is the CH58x one): dcd_ch32x035.c is ours */
#define CFG_TUSB_MCU              OPT_MCU_NONE
#define CFG_TUSB_OS               OPT_OS_NONE
#define TUP_DCD_ENDPOINT_MAX      8 /* EP0-EP7 (RM 18) */
#define CFG_TUSB_DEBUG            0

#define CFG_TUD_ENABLED           1
#define CFG_TUD_MAX_SPEED         OPT_MODE_FULL_SPEED
#define CFG_TUD_ENDPOINT0_SIZE    64

#define CFG_TUSB_MEM_SECTION
#define CFG_TUSB_MEM_ALIGN        __attribute__ ((aligned(4)))

#define CFG_TUD_USBTMC                0 /* custom class driver: gpib-core usbtmc.c */
#define CFG_TUD_CDC                   1
#define CFG_TUD_DFU_RUNTIME           1

#define CFG_TUD_CDC_RX_BUFSIZE        256
#define CFG_TUD_CDC_TX_BUFSIZE        256
#define CFG_TUD_CDC_EP_BUFSIZE        64

#endif /* TUSB_CONFIG_H_ */
