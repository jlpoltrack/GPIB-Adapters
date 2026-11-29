/*
 * TinyUSB device driver for the CH32X035's USBFS (RM 18), plus the board's USB pins, clock and connect/disconnect.
 * Derived from TinyUSB's src/portable/wch/dcd_ch32_usbfs.c (its CH58x path: the X035 has the same register map,
 * combined per-endpoint control byte, EP4 sharing EP0's buffer and no reliable auto-toggle; WCH's X035 EVT toggles
 * by hand too). Register behaviour follows WCH's EVT USB/USBFS/DEVICE examples.
 *
 * The MIT License (MIT)
 *
 * Copyright (c) 2024 Matthew Tran
 * Copyright (c) 2024 hathach
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#include <stddef.h>
#include <string.h>
#include "board.h"
#include "tusb.h"
#include "device/dcd.h"

#define EP_MAX TUP_DCD_ENDPOINT_MAX /* EP0-EP7 */
#define EP_MPS 64u

/* ch32x035_usb.h values (not vendored: its USB_* names clash with TinyUSB's) */
#define UC_DEV_PU_EN   0x20u
#define UC_INT_BUSY    0x08u /* NAK while an interrupt flag is pending */
#define UC_RESET_SIE   0x04u
#define UC_CLR_ALL     0x02u
#define UC_DMA_EN      0x01u
#define UIE_SUSPEND    0x04u
#define UIE_TRANSFER   0x02u
#define UIE_BUS_RST    0x01u
#define UIF_SUSPEND    0x04u
#define UIF_TRANSFER   0x02u
#define UIF_BUS_RST    0x01u
#define UIS_TOG_OK     0x40u
#define UMS_SUSPEND    0x04u
#define UD_PD_DIS      0x80u
#define UD_LOW_SPEED   0x04u
#define UD_PORT_EN     0x01u
#define UDA_GP_BIT     0x80u
#define UEP_T_RES_MASK 0x03u /* per-endpoint control: IN response [1:0], OUT response [3:2], toggles 6 / 7 */
#define UEP_T_RES_ACK  0x00u
#define UEP_T_RES_NAK  0x02u
#define UEP_T_RES_STALL 0x03u
#define UEP_T_TOG      0x40u
#define UEP_R_RES_MASK 0x0Cu
#define UEP_R_RES_ACK  0x00u
#define UEP_R_RES_NAK  0x08u
#define UEP_R_RES_STALL 0x0Cu
#define UEP_R_TOG      0x80u

#define PID_OUT   0
#define PID_IN    2
#define PID_SETUP 3

/* the header against RM 18.2: per-endpoint registers in two blocks, 4 bytes each (EP4 has no DMA register) */
_Static_assert(offsetof(USBFSD_TypeDef, UEP0_DMA) == 0x10, "USBFSD layout");
_Static_assert(offsetof(USBFSD_TypeDef, UEP0_TX_LEN) == 0x20, "USBFSD layout");
_Static_assert(offsetof(USBFSD_TypeDef, UEP4_TX_LEN) == 0x30, "USBFSD layout");
_Static_assert(offsetof(USBFSD_TypeDef, UEP5_DMA) == 0x54, "USBFSD layout");
_Static_assert(offsetof(USBFSD_TypeDef, UEP5_TX_LEN) == 0x64, "USBFSD layout");

#define USBD USBFSD

static volatile uint16_t *ep_tx_len(uint8_t ep)
{
	return (ep <= 4u) ? &USBD->UEP0_TX_LEN + 2u * ep : &USBD->UEP5_TX_LEN + 2u * (ep - 5u);
}

static volatile uint16_t *ep_ctrl(uint8_t ep)
{
	return (ep <= 4u) ? &USBD->UEP0_CTRL_H + 2u * ep : &USBD->UEP5_CTRL_H + 2u * (ep - 5u);
}

static volatile uint32_t *ep_dma(uint8_t ep) /* not EP4 */
{
	return (ep <= 3u) ? &USBD->UEP0_DMA + ep : &USBD->UEP5_DMA + (ep - 5u);
}

typedef struct {
	bool valid;
	uint8_t *buffer;
	uint16_t len;
	uint16_t processed_len;
	uint16_t max_size;
} xfer_t;

/* EP0 and EP4 share one region (EP0, EP4 OUT, EP4 IN, RM 18.2.1.8 Table 18-2); the others are OUT then IN, 64 bytes */
static struct {
	bool ep0_tog;
	uint8_t pending_addr; /* SET_ADDRESS: applied in the ISR once its status stage is out */
	xfer_t xfer[EP_MAX][2];
	__attribute__((aligned(4))) uint8_t ep0_ep4[3][EP_MPS];
	__attribute__((aligned(4))) uint8_t ep[EP_MAX][2][EP_MPS]; /* [0] and [4] unused */
} s;

static uint8_t *ep_out_buf(uint8_t ep)
{
	return (ep == 0) ? s.ep0_ep4[0] : (ep == 4) ? s.ep0_ep4[1] : s.ep[ep][TUSB_DIR_OUT];
}

static uint8_t *ep_in_buf(uint8_t ep)
{
	return (ep == 0) ? s.ep0_ep4[0] : (ep == 4) ? s.ep0_ep4[2] : s.ep[ep][TUSB_DIR_IN];
}

/* IN side (response, toggle) or OUT side, keeping the other */
static void ep_tx_set(uint8_t ep, uint16_t res, bool tog)
{
	volatile uint16_t *c = ep_ctrl(ep);
	*c = (uint16_t)((*c & (UEP_R_RES_MASK | UEP_R_TOG)) | res | (tog ? UEP_T_TOG : 0u));
}

static void ep_rx_set(uint8_t ep, uint16_t res, bool tog)
{
	volatile uint16_t *c = ep_ctrl(ep);
	*c = (uint16_t)((*c & (UEP_T_RES_MASK | UEP_T_TOG)) | res | (tog ? UEP_R_TOG : 0u));
}

static void ep_tx_res(uint8_t ep, uint16_t res)
{
	volatile uint16_t *c = ep_ctrl(ep);
	*c = (uint16_t)((*c & ~UEP_T_RES_MASK) | res);
}

static void ep_rx_res(uint8_t ep, uint16_t res)
{
	volatile uint16_t *c = ep_ctrl(ep);
	*c = (uint16_t)((*c & ~UEP_R_RES_MASK) | res);
}

static void update_in(uint8_t rhport, uint8_t ep, bool force)
{
	xfer_t *x = &s.xfer[ep][TUSB_DIR_IN];

	if (!x->valid)
		return;
	if (force || x->len) {
		uint16_t n = TU_MIN(TU_MIN(x->max_size, x->len), (uint16_t)EP_MPS);
		if (n)
			memcpy(ep_in_buf(ep), x->buffer, n);
		x->buffer += n;
		x->len = (uint16_t)(x->len - n);
		x->processed_len = (uint16_t)(x->processed_len + n);
		*ep_tx_len(ep) = n;
		if (ep == 0) {
			ep_tx_set(0, UEP_T_RES_ACK, s.ep0_tog);
			s.ep0_tog = !s.ep0_tog;
		} else {
			ep_tx_res(ep, UEP_T_RES_ACK);
		}
	} else {
		x->valid = false;
		if (ep == 0)
			ep_tx_set(0, UEP_T_RES_NAK, s.ep0_tog);
		else
			ep_tx_res(ep, UEP_T_RES_NAK);
		dcd_event_xfer_complete(rhport, ep | TUSB_DIR_IN_MASK, x->processed_len, XFER_RESULT_SUCCESS, true);
	}
}

static void update_out(uint8_t rhport, uint8_t ep, uint16_t rx_len)
{
	xfer_t *x = &s.xfer[ep][TUSB_DIR_OUT];

	if (!x->valid)
		return;
	uint16_t n = TU_MIN(TU_MIN(x->max_size, x->len), TU_MIN(rx_len, (uint16_t)EP_MPS));
	if (n)
		memcpy(x->buffer, ep_out_buf(ep), n);
	x->buffer += n;
	x->len = (uint16_t)(x->len - n);
	x->processed_len = (uint16_t)(x->processed_len + n);
	if ((x->len == 0) || (n < x->max_size)) {
		x->valid = false;
		dcd_event_xfer_complete(rhport, ep, x->processed_len, XFER_RESULT_SUCCESS, true);
	}
	ep_rx_res(ep, ((ep != 0) && x->valid) ? UEP_R_RES_ACK : UEP_R_RES_NAK);
}

static void reset_ep_ctrls(void)
{
	for (uint8_t ep = 1; ep < EP_MAX; ep++) {
		if (ep != 4)
			*ep_dma(ep) = (uint32_t)(uintptr_t)s.ep[ep][TUSB_DIR_OUT];
		*ep_tx_len(ep) = 0;
		*ep_ctrl(ep) = UEP_T_RES_NAK | UEP_R_RES_NAK;
	}
}

bool dcd_init(uint8_t rhport, const tusb_rhport_init_t *rh_init)
{
	(void)rh_init;
	USBD->BASE_CTRL = UC_RESET_SIE | UC_CLR_ALL;
	board_delay_us(10);
	USBD->BASE_CTRL = 0;
	USBD->UDEV_CTRL = UD_PD_DIS | UD_PORT_EN;
	USBD->DEV_ADDR = 0;

	*ep_dma(0) = (uint32_t)(uintptr_t)s.ep0_ep4[0];
	*ep_tx_len(0) = 0;
	*ep_ctrl(0) = UEP_T_RES_NAK | UEP_R_RES_ACK;
	USBD->UEP4_1_MOD = 0xCC; /* EP1 and EP4 OUT + IN, single buffers */
	USBD->UEP2_3_MOD = 0xCC;
	USBD->UEP567_MOD = 0x3F;
	reset_ep_ctrls();

	USBD->INT_FG = 0xFF;
	USBD->INT_EN = UIE_BUS_RST | UIE_TRANSFER | UIE_SUSPEND;
	USBD->BASE_CTRL = UC_INT_BUSY | UC_DMA_EN;
	dcd_connect(rhport);
	return true;
}

void dcd_int_handler(uint8_t rhport)
{
	uint8_t status = USBD->INT_FG;

	if (status & UIF_TRANSFER) {
		uint8_t int_st = USBD->INT_ST;
		uint8_t ep = int_st & 0x0Fu, token = (int_st >> 4) & 0x03u;
		uint16_t rx_len = USBD->RX_LEN;

		switch (token) {
		case PID_OUT:
			/* a repeated packet (lost ACK) keeps its toggle and is dropped; EP0 follows the SETUP flow */
			if ((ep != 0) && !(int_st & UIS_TOG_OK))
				break;
			*ep_ctrl(ep) ^= UEP_R_TOG;
			update_out(rhport, ep, rx_len);
			break;
		case PID_IN:
			if (ep != 0) {
				*ep_ctrl(ep) ^= UEP_T_TOG;
			} else if (s.pending_addr) { /* the SET_ADDRESS status IN is done: no wait for the task */
				USBD->DEV_ADDR = (uint8_t)((USBD->DEV_ADDR & UDA_GP_BIT) | s.pending_addr);
				s.pending_addr = 0;
			}
			update_in(rhport, ep, false);
			break;
		case PID_SETUP: {
			const tusb_control_request_t *setup = (const tusb_control_request_t *)(const void *)ep_out_buf(0);
			ep_tx_set(0, UEP_T_RES_NAK, false);
			s.ep0_tog = true;
			s.xfer[0][TUSB_DIR_OUT].valid = false; /* a new SETUP supersedes the transfer in flight */
			s.xfer[0][TUSB_DIR_IN].valid = false;
			ep_rx_set(0, (setup->wLength == 0) ? UEP_R_RES_ACK : UEP_R_RES_NAK, true); /* data / status: DATA1 */
			dcd_event_setup_received(rhport, ep_out_buf(0), true);
			break;
		}
		default:
			break;
		}
		USBD->INT_FG = UIF_TRANSFER;
	} else if (status & UIF_BUS_RST) {
		s.ep0_tog = true;
		s.pending_addr = 0;
		s.xfer[0][TUSB_DIR_OUT].max_size = 64;
		s.xfer[0][TUSB_DIR_IN].max_size = 64;
		dcd_event_bus_reset(rhport, (USBD->UDEV_CTRL & UD_LOW_SPEED) ? TUSB_SPEED_LOW : TUSB_SPEED_FULL, true);
		USBD->DEV_ADDR = 0;
		ep_rx_set(0, UEP_R_RES_ACK, false);
		reset_ep_ctrls();
		USBD->INT_FG = UIF_BUS_RST;
	} else if (status & UIF_SUSPEND) {
		/* one interrupt for suspend and resume: MIS_ST tells them apart */
		dcd_event_t event = { .rhport = rhport,
		                      .event_id = (USBD->MIS_ST & UMS_SUSPEND) ? DCD_EVENT_SUSPEND : DCD_EVENT_RESUME };
		dcd_event_handler(&event, true);
		USBD->INT_FG = UIF_SUSPEND;
	} else {
		USBD->INT_FG = status;
	}
}

void dcd_int_enable(uint8_t rhport)
{
	(void)rhport;
	NVIC_EnableIRQ(USBFS_IRQn);
}

void dcd_int_disable(uint8_t rhport)
{
	(void)rhport;
	NVIC_DisableIRQ(USBFS_IRQn);
}

/* status stage first; the ISR applies the address when it is out (a settings write can hold the task ~4 ms) */
void dcd_set_address(uint8_t rhport, uint8_t dev_addr)
{
	dcd_int_disable(rhport);
	s.pending_addr = dev_addr & 0x7Fu;
	dcd_int_enable(rhport);
	dcd_edpt_xfer(rhport, 0x80, NULL, 0, false);
}

void dcd_edpt0_status_complete(uint8_t rhport, const tusb_control_request_t *request)
{
	(void)rhport;
	(void)request;
}

void dcd_remote_wakeup(uint8_t rhport)
{
	(void)rhport;
}

/* D+ pull-up: PC17 as a pull-up input (OUTDR 1) with AFIO UDP_PUE = 10 kΩ (RM 8.3.2.4, USB_IOEN) */
void dcd_connect(uint8_t rhport)
{
	(void)rhport;
	USBD->BASE_CTRL |= UC_DEV_PU_EN;
	GPIOC->BSXR = 1u << (17 - 16);
	board_pin_cfg(GPIOC, 17, 0x8u);
}

void dcd_disconnect(uint8_t rhport)
{
	(void)rhport;
	board_pin_cfg(GPIOC, 17, 0x4u);
	GPIOC->BSXR = 1u << (17 - 16 + 16);
	USBD->BASE_CTRL &= (uint8_t)~UC_DEV_PU_EN;
}

void dcd_sof_enable(uint8_t rhport, bool en)
{
	(void)rhport;
	(void)en;
}

bool dcd_edpt_open(uint8_t rhport, const tusb_desc_endpoint_t *desc_ep)
{
	uint8_t ep = tu_edpt_number(desc_ep->bEndpointAddress);
	uint8_t dir = tu_edpt_dir(desc_ep->bEndpointAddress);
	uint16_t mps = tu_edpt_packet_size(desc_ep);

	TU_ASSERT(ep < EP_MAX);
	TU_ASSERT(desc_ep->bmAttributes.xfer != TUSB_XFER_ISOCHRONOUS); /* not needed, not done */
	TU_ASSERT(mps && (mps <= EP_MPS));
	dcd_int_disable(rhport); /* the ISR flips toggles in the same control register */
	s.xfer[ep][dir].max_size = mps;
	if (ep != 0) { /* opening resets the toggle to DATA0 */
		if (dir == TUSB_DIR_OUT)
			ep_rx_set(ep, UEP_R_RES_NAK, false);
		else
			ep_tx_set(ep, UEP_T_RES_NAK, false);
	}
	dcd_int_enable(rhport);
	return true;
}

void dcd_edpt_close_all(uint8_t rhport)
{
	(void)rhport;
}

bool dcd_edpt_iso_alloc(uint8_t rhport, uint8_t ep_addr, uint16_t largest_packet_size)
{
	(void)rhport;
	(void)ep_addr;
	(void)largest_packet_size;
	return false;
}

bool dcd_edpt_iso_activate(uint8_t rhport, const tusb_desc_endpoint_t *desc_ep)
{
	(void)rhport;
	(void)desc_ep;
	return false;
}

bool dcd_edpt_xfer(uint8_t rhport, uint8_t ep_addr, uint8_t *buffer, uint16_t total_bytes, bool is_isr)
{
	(void)is_isr;
	uint8_t ep = tu_edpt_number(ep_addr);
	uint8_t dir = tu_edpt_dir(ep_addr);
	xfer_t *x = &s.xfer[ep][dir];

	/* the ISR read-modify-writes the same control register (toggles): keep it out while arming */
	dcd_int_disable(rhport);
	x->valid = true;
	x->buffer = buffer;
	x->len = total_bytes;
	x->processed_len = 0;
	if (dir == TUSB_DIR_IN)
		update_in(rhport, ep, true);
	else
		ep_rx_res(ep, UEP_R_RES_ACK);
	dcd_int_enable(rhport);
	return true;
}

void dcd_edpt_stall(uint8_t rhport, uint8_t ep_addr)
{
	uint8_t ep = tu_edpt_number(ep_addr);

	dcd_int_disable(rhport);
	if (tu_edpt_dir(ep_addr) == TUSB_DIR_OUT) {
		ep_rx_res(ep, UEP_R_RES_STALL);
	} else {
		if (ep == 0)
			*ep_tx_len(0) = 0;
		ep_tx_res(ep, UEP_T_RES_STALL);
	}
	dcd_int_enable(rhport);
}

void dcd_edpt_clear_stall(uint8_t rhport, uint8_t ep_addr)
{
	uint8_t ep = tu_edpt_number(ep_addr);

	dcd_int_disable(rhport);
	if (ep == 0) {
		if (tu_edpt_dir(ep_addr) == TUSB_DIR_OUT)
			ep_rx_res(0, UEP_R_RES_ACK);
	} else if (tu_edpt_dir(ep_addr) == TUSB_DIR_OUT) { /* clear-stall resets the toggle to DATA0 */
		ep_rx_set(ep, UEP_R_RES_NAK, false);
	} else {
		ep_tx_set(ep, UEP_T_RES_NAK, false);
	}
	dcd_int_enable(rhport);
}

/*------------------------------------------------------------------------------------------------------------*/
/* Board: clock, pins and the PHY's 5 V setup (docs/hardware.md, decision 2) */

/* Module reset for clean registers; PC16 floating, PC17 floating until dcd_connect(); PHY buck on (VDD ≈ 4.7 V) */
void board_usb_connect(void)
{
	RCC->APB2PCENR |= RCC_AFIOEN | RCC_IOPCEN;
	RCC->AHBRSTR |= RCC_USBFSRST;
	RCC->AHBRSTR &= ~RCC_USBFSRST;
	RCC->AHBPCENR |= RCC_USBFS;
	GPIOC->BSXR = (1u << (16 - 16 + 16)) | (1u << (17 - 16 + 16));
	board_pin_cfg(GPIOC, 16, 0x4u);
	board_pin_cfg(GPIOC, 17, 0x4u);
	AFIO->CTLR = (AFIO->CTLR & ~(AFIO_CTLR_UDP_PUE | AFIO_CTLR_UDM_PUE | AFIO_CTLR_USB_PHY_V33)) |
	             AFIO_CTLR_UDP_PUE_1 | AFIO_CTLR_USB_IOEN;
}

/* pull-up off first so the host sees the detach, then the controller and its pins (WCH EVT's order) */
void board_usb_disconnect(void)
{
	NVIC_DisableIRQ(USBFS_IRQn);
	if (RCC->AHBPCENR & RCC_USBFS) {
		dcd_disconnect(0);
		USBD->BASE_CTRL = UC_RESET_SIE | UC_CLR_ALL;
		board_delay_us(10);
		USBD->BASE_CTRL = 0;
	}
	AFIO->CTLR &= ~(AFIO_CTLR_UDP_PUE | AFIO_CTLR_UDM_PUE | AFIO_CTLR_USB_IOEN);
	RCC->AHBPCENR &= ~RCC_USBFS;
}
