#include <string.h>
#include "CH58x_common.h"
#include "utils.h"
#include "host.h"

uint8_t *usbh_tx, *usbh_rx;
static uint16_t dma2, dma3;	/* what the device side had there */

void usbh_start(void)
{
	PFIC_DisableIRQ(USB_IRQn);
	R8_USB_CTRL = 0;
	/* off with our own pull-up, or we would find ourselves */
	R16_PIN_ANALOG_IE &= ~RB_PIN_USB_DP_PU;
	usbh_rx = hiddev_buf();		/* not in use now */
	usbh_tx = usbh_rx + 64;
	dma2 = R16_UEP2_DMA;
	dma3 = R16_UEP3_DMA;

	R8_USB_CTRL = RB_UC_HOST_MODE;
	R8_UHOST_CTRL = 0;		/* pull-downs on, port off */
	R8_USB_DEV_AD = 0;
	R8_UH_EP_MOD = RB_UH_EP_TX_EN | RB_UH_EP_RX_EN;
	R16_UH_RX_DMA = (uint16_t)(uint32_t)usbh_rx;
	R16_UH_TX_DMA = (uint16_t)(uint32_t)usbh_tx;
	R8_UH_RX_CTRL = 0;
	R8_UH_TX_CTRL = 0;
	R8_UH_EP_PID = 0;
	R8_USB_CTRL = RB_UC_HOST_MODE | RB_UC_INT_BUSY | RB_UC_DMA_EN;
	R8_UH_SETUP = RB_UH_SOF_EN;
	R8_USB_INT_FG = 0xFF;
	R8_USB_INT_EN = RB_UIE_TRANSFER | RB_UIE_DETECT;
}

void usbh_stop(void)
{
	R8_UH_EP_PID = 0;
	R8_UH_SETUP = 0;
	R8_USB_INT_EN = 0;
	R8_UHOST_CTRL = 0;
	R8_USB_CTRL = 0;
	R16_UEP2_DMA = dma2;
	R16_UEP3_DMA = dma3;
	usb_device_on();
	PFIC_ClearPendingIRQ(USB_IRQn);
	PFIC_EnableIRQ(USB_IRQn);
}

int usbh_attached(void)
{
	return (R8_USB_MIS_ST & (RB_UMS_DEV_ATTACH | RB_UMS_DM_LEVEL)) == RB_UMS_DEV_ATTACH;
}

void usbh_reset(int on)
{
	if (on) {
		R8_USB_DEV_AD = 0;
		R8_UHOST_CTRL = RB_UH_BUS_RESET;
	} else {
		R8_UHOST_CTRL = 0;
		mDelayuS(250);
		R8_USB_INT_FG = RB_UIF_DETECT;
	}
}

/* the port goes off by itself when the device seems to be gone */
void usbh_enable(void)
{
	if (!(R8_UHOST_CTRL & RB_UH_PORT_EN))
		R8_UHOST_CTRL |= RB_UH_PORT_EN;
}

void usbh_address(uint8_t ad)
{
	R8_USB_DEV_AD = ad;
}

/* -> the answer's PID, 0 = none */
static int transact(uint8_t pid, uint8_t ep)
{
	R8_UH_EP_PID = pid << 4 | ep;
	R8_USB_INT_FG = RB_UIF_TRANSFER;
	/* far longer than a packet and its answer take (about 60 us) */
	for (int i = 0; i < 3000 && !(R8_USB_INT_FG & RB_UIF_TRANSFER); i++)
		;
	R8_UH_EP_PID = 0;
	if (!(R8_USB_INT_FG & RB_UIF_TRANSFER))
		return 0;
	return R8_USB_INT_ST & MASK_UIS_H_RES;
}

static int out(uint8_t pid, uint8_t ep, int tog, uint8_t len)
{
	R8_UH_TX_LEN = len;
	R8_UH_TX_CTRL = tog ? RB_UH_T_TOG : 0;
	int r = transact(pid, ep);
	return r == USB_PID_ACK ? USBH_OK : r == USB_PID_NAK ? USBH_NAK : r ? USBH_BAD : USBH_NONE;
}

int usbh_out(uint8_t ep, int tog, uint8_t len)
{
	return out(USB_PID_OUT, ep, tog, len);
}

int usbh_in(uint8_t ep, int tog, uint8_t *len, int *got_tog)
{
	usbh_rx[0] = 0;		/* so nothing old is ever taken for an answer */
	R8_UH_RX_CTRL = tog ? RB_UH_R_TOG : 0;
	int r = transact(USB_PID_IN, ep);
	if (r == USB_PID_DATA0 || r == USB_PID_DATA1) {
		*len = R8_USB_RX_LEN;
		*got_tog = r == USB_PID_DATA1;
		return USBH_OK;
	}
	return r == USB_PID_NAK ? USBH_NAK : r ? USBH_BAD : USBH_NONE;
}

int usbh_ctrl(uint8_t type, uint8_t req, uint16_t value, uint8_t want, uint8_t *got)
{
	uint8_t setup[8] = { type, req, value, value >> 8, 0, 0, want, 0 }, len = 0;
	int r = USBH_NONE, tog, reads = want ? 2 : 1;

	memcpy(usbh_tx, setup, 8);
	for (int i = 0; i < 5 && r != USBH_OK; i++) {
		r = out(USB_PID_SETUP, 0, 0, 8);
		mDelayuS(100);
	}
	/* the data and then an empty packet back, or only an empty one from it */
	while (r == USBH_OK && reads) {
		for (int i = 0; i < 300; i++) {
			r = reads == 1 && want ? out(USB_PID_OUT, 0, 1, 0) : usbh_in(0, 1, &len, &tog);
			if (r != USBH_NAK && r != USBH_NONE)
				break;
			mDelayuS(100);
		}
		if (r == USBH_OK && got && reads == 2)
			*got = len;
		reads--;
	}
	return r;
}
