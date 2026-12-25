#ifndef __USBSEND_H__
#define __USBSEND_H__

/* USB-Send: a clip or clock over the cable to another badge. After the start,
 * usbsend_poll() does the work: it returns the ticks (625 us) until it wants to
 * be called again, 0 = at once, -1 = it's over. */
int usbsend_start(int id);	/* -1: there is no such clip */
int usbsend_poll(void);
void usbsend_stop(void);	/* fine if nothing is going on */

/* main.c: */
void usbsend_show(const char *top, const char *bottom);
int usbsend_wanted(void);	/* 0: something else has taken over the screen */

#endif /* __USBSEND_H__ */
