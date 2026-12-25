#ifndef __USB_HOST_H__
#define __USB_HOST_H__

#include <stdint.h>

/* The badge as the USB host, on the same port: for another badge at the other
 * end of the cable. Polled, no interrupts. See usbsend.c. */

enum { USBH_OK, USBH_NAK, USBH_NONE, USBH_BAD };	/* NONE: no answer at all */

extern uint8_t *usbh_tx, *usbh_rx;	/* 64 bytes each */

void usbh_start(void);		/* no longer a USB device */
void usbh_stop(void);		/* a USB device again */
int usbh_attached(void);	/* a full-speed device is there */
void usbh_reset(int on);	/* hold the bus in reset, 10-20 ms */
void usbh_enable(void);		/* after the reset, and again while it settles */
void usbh_address(uint8_t ad);

/* One packet of up to 64 bytes. tog: DATA0 or 1 */
int usbh_out(uint8_t ep, int tog, uint8_t len);
int usbh_in(uint8_t ep, int tog, uint8_t *len, int *got_tog);
/* A request to endpoint 0; what it reads is in usbh_rx. Takes up to 100 ms */
int usbh_ctrl(uint8_t type, uint8_t req, uint16_t value, uint8_t want, uint8_t *got);

#endif /* __USB_HOST_H__ */
