#include <stdint.h>
#include <memory.h>

#include "CH58x_common.h"

#include "../utils.h"
#include "../debug.h"

#define NOTI_EP_NUM   (2)
#define DATA_EP_NUM   (3)
#define ACM_IF_NUM    (1)

#define USB_DESCTYPE_CS_INTERFACE 0x24

#ifndef MIN
#define MIN(x, y) (((x) < (y)) ? (x) : (y))
#endif

static __attribute__((aligned(4))) uint8_t noti_ep_buf[64 + 64]; 
static uint8_t *const noti_ep_out = noti_ep_buf;
static uint8_t *const noti_ep_in = noti_ep_buf + 64;

static __attribute__((aligned(4))) uint8_t data_ep_buf[64 + 64]; 
static uint8_t *const data_ep_out = data_ep_buf;
static uint8_t *const data_ep_in = data_ep_buf + 64;

static void (*on_write)(uint8_t *buf, uint16_t len);

/* CDC Communication interface. The data endpoints are in it too, instead of in a
 * CDC data interface of their own. macOS makes no serial port for that, so the
 * web app hides USB Serial there: see 4BIT_FW.md, "USB HID and USB Serial". */
static USB_ITF_DESCR acm_if_desc = {
	.bLength = sizeof(USB_ITF_DESCR),
	.bDescriptorType = USB_DESCR_TYP_INTERF,
	.bInterfaceNumber = ACM_IF_NUM,
	.bAlternateSetting = 0,
	.bNumEndpoints = 3, // A Notification and RX/TX Endpoint

	.bInterfaceClass = 0x02, /* Communications and CDC Control */
	.bInterfaceSubClass = 2, /* ACM subclass */
	.bInterfaceProtocol = 1, /* AT Command V.250 protocol */

	.iInterface = 0 /* No string descriptor */
};

/* Header Functional descriptor */
static uint8_t header_func_desc[] = {
	5,                          /* bLength */
	USB_DESCTYPE_CS_INTERFACE,  /* bDescriptortype */
	0x00,       /* bDescriptorsubtype, HEADER */
	0x10, 0x01, /* bcdCDC */
};

/* ACM Functional descriptor */
static uint8_t acm_func_desc[] = {
	4,                          /* bLength */
	USB_DESCTYPE_CS_INTERFACE,  /* bDescriptortype */
	0x02,    /* bDescriptorsubtype, ABSTRACT CONTROL MANAGEMENT */
	0x02,    /* bmCapabilities: Supports subset of ACM commands */
};

/* Call Management Functional descriptor */
static uint8_t callmgr_func_desc[] = {
	4,                          /* bLength */
	USB_DESCTYPE_CS_INTERFACE,  /* bDescriptortype */
	0x01,    /* bDescriptorsubtype, CALL MANAGEMENT */
	0x03,    /* bmCapabilities, DIY */
};

/* Notification Endpoint descriptor */
static USB_ENDP_DESCR noti_ep_desc = {
	.bLength = sizeof(USB_ENDP_DESCR),
	.bDescriptorType = USB_DESCR_TYP_ENDP,
	.bEndpointAddress = 0x80 | NOTI_EP_NUM, /* IN endpoint */
	.bmAttributes = 0x03,       /* Interrupt transfer */
	.wMaxPacketSize = 64,       /* bytes */
	.bInterval = 0xff
};

/* Data TX Endpoint descriptor */
static USB_ENDP_DESCR tx_ep_desc = {
	.bLength = sizeof(USB_ENDP_DESCR),
	.bDescriptorType = USB_DESCR_TYP_ENDP,
	.bEndpointAddress = 0x80 | DATA_EP_NUM, /* IN endpoint */
	.bmAttributes = 0x02,       /* Bulk */
	.wMaxPacketSize = MAX_PACKET_SIZE,       /* bytes */
	.bInterval = 0xff
};

/* Data RX Endpoint descriptor */
static USB_ENDP_DESCR rx_ep_desc = {
	.bLength = sizeof(USB_ENDP_DESCR),
	.bDescriptorType = USB_DESCR_TYP_ENDP,
	.bEndpointAddress = DATA_EP_NUM, /* OUT endpoint */
	.bmAttributes = 0x02,       /* Bulk */
	.wMaxPacketSize = MAX_PACKET_SIZE,       /* bytes */
	.bInterval = 0xff
};

/* CDC class requests (bRequest) */
#define CDC_SET_LINE_CODING        0x20
#define CDC_GET_LINE_CODING        0x21
#define CDC_SET_CONTROL_LINE_STATE 0x22
#define CDC_SEND_BREAK             0x23

/* dwDTERate (LE), bCharFormat, bParityType, bDataBits. Only stored and handed
 * back: the data moves at USB speed whatever the host sets. 115200 8N1. */
static uint8_t line_coding[7] = { 0x00, 0xc2, 0x01, 0x00, 0, 0, 8 };

static void set_line_coding_data(uint8_t *buf, uint8_t len)
{
	memcpy(line_coding, buf, MIN(len, sizeof(line_coding)));
	ctrl_ack();
}

/* Windows' usbser.sys sends SET_LINE_CODING and SET_CONTROL_LINE_STATE when
 * a port is opened and fails the open if they go unanswered; Linux does not
 * wait for them, which is why the port only ever worked there. */
static void cdc_request_handler(USB_SETUP_REQ * request)
{
	_TRACE();
	/* ctrl.c routes every EP0 token here while ep0buf still holds our
	 * setup packet; only the SETUP itself needs an answer. */
	if ((R8_USB_INT_ST & MASK_UIS_TOKEN) != UIS_TOKEN_SETUP)
		return;

	switch (request->bRequest) {
	case CDC_SET_LINE_CODING:
		ctrl_expect_out(set_line_coding_data);
		break;

	case CDC_GET_LINE_CODING:
		ctrl_start_load_block(line_coding,
				MIN(request->wLength, sizeof(line_coding)));
		break;

	case CDC_SET_CONTROL_LINE_STATE:	/* DTR/RTS: nothing to switch */
	case CDC_SEND_BREAK:
		ctrl_ack();
		break;

	default:
		break;
	}
}

static void noti_ep_handler()
{
	_TRACE();
	// Handle Subclass Request here
}

static volatile uint16_t transferred;
static int in_tog;		/* DATA0/1 of the next IN packet */
static uint8_t reply_len;	/* armed by cdc_reply() after the OUT ack */
static int zlp_due;		/* a full-size reply needs a ZLP to end it */

/* Same scheme as hiddev.c: arm IN only via the T_* bits, so the OUT side
 * (and its data toggle) is never touched by a reply. */
static void arm_in(uint8_t len)
{
	R8_UEP3_T_LEN = len;
	R8_UEP3_CTRL = (R8_UEP3_CTRL & ~(MASK_UEP_T_RES | RB_UEP_T_TOG))
		| UEP_T_RES_ACK | (in_tog ? RB_UEP_T_TOG : 0);
	in_tog = !in_tog;
	transferred = 0;
}

static void data_ep_handler()
{
	_TRACE();

	uint8_t token = R8_USB_INT_ST & MASK_UIS_TOKEN;
	switch(token) {
	case UIS_TOKEN_OUT:
		if (on_write)
			on_write(data_ep_out, R8_USB_RX_LEN);
		/* Only the OUT (R_*) side. This used set_handshake(), which
		 * also queued a zero-length IN after every OUT. */
		R8_UEP3_CTRL = ((R8_UEP3_CTRL & ~MASK_UEP_R_RES) | UEP_R_RES_ACK)
			^ RB_UEP_R_TOG;
		if (reply_len) {
			arm_in(reply_len);
			zlp_due = (reply_len == MAX_PACKET_SIZE);
			reply_len = 0;
		}
		break;

	case UIS_TOKEN_IN:
		if (zlp_due) {
			zlp_due = 0;
			arm_in(0);
			break;
		}
		/* sent: NAK until the next one instead of resending it */
		R8_UEP3_CTRL = (R8_UEP3_CTRL & ~MASK_UEP_T_RES) | UEP_T_RES_NAK;
		transferred = 1;
		break;
	
	default:
		break;
	}
}

// In case we want to send something to the host,
// or want to see the log over ttyACMx
void cdc_fill_IN(uint8_t *buf, uint8_t len)
{
	if (R8_USB_CTRL & RB_UC_HOST_MODE)	/* its registers are the host's now */
		return;
	if (len > tx_ep_desc.wMaxPacketSize)
		return;

	memcpy(data_ep_in, buf, len);
	arm_in(len);
}

/* Queue a reply to the OUT packet currently being handled (call it from the
 * on_write callback). It is armed once the OUT has been acknowledged. */
void cdc_reply(uint8_t *buf, uint8_t len)
{
	if (len > tx_ep_desc.wMaxPacketSize)
		return;
	memcpy(data_ep_in, buf, len);
	reply_len = len;
}

static int wait_until_sent(uint16_t timeout_ms)
{
	while(timeout_ms--) {
		if (transferred) {
			return 0;
		}
		DelayMs(1);
	}
	return -1;
}

int cdc_tx_poll(uint8_t *buf, int len, uint16_t timeout_ms)
{
	int i = 0;
	while (len > tx_ep_desc.wMaxPacketSize) {
		cdc_fill_IN(buf + i, tx_ep_desc.wMaxPacketSize);
		if (wait_until_sent(timeout_ms))
			return -1;

		i += tx_ep_desc.wMaxPacketSize;
		len -= tx_ep_desc.wMaxPacketSize;
	}
	cdc_fill_IN(buf + i, len);
	if (wait_until_sent(timeout_ms))
		return -1;

	return 0;
}

void cdc_onWrite(void (*cb)(uint8_t *buf, uint16_t len))
{
	on_write = cb;
}

void cdc_acm_init()
{
	cfg_desc_append(&acm_if_desc);
	cfg_desc_append(header_func_desc);
	cfg_desc_append(acm_func_desc);
	cfg_desc_append(callmgr_func_desc);

	cfg_desc_append(&noti_ep_desc);
	cfg_desc_append(&rx_ep_desc);
	cfg_desc_append(&tx_ep_desc);

	if_cb_register(ACM_IF_NUM, cdc_request_handler);
	ep_cb_register(NOTI_EP_NUM, noti_ep_handler);
	ep_cb_register(DATA_EP_NUM, data_ep_handler);

	dma_register(NOTI_EP_NUM, noti_ep_buf);
	dma_register(DATA_EP_NUM, data_ep_buf);
}