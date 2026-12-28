#ifndef __PLUG_H__
#define __PLUG_H__

#include <stdint.h>

/* The animation when power is plugged in, over whatever is on: see plug.c */
extern volatile int plug_on;			/* the LEDs show fb_plug */
extern volatile uint16_t fb_plug[4][44];	/* like fb_grey */

void plug_init(uint8_t taskid);	/* the boot is over; the task to use */
uint16_t plug_events(uint16_t events);	/* what that task got, but bit 0 */
void plug_stop(void);		/* a button was pressed, or a stream begins */

/* main.c: what is on under it, the levels of one column */
void shown_column(int x, uint8_t *level);
/* main.c: the screen is somebody else's now (a stream, USB-Send) */
int plug_unwanted(void);

/* usb/ctrl.c: goes up with every request from a computer */
extern volatile uint8_t usb_asked;
int usb_asleep(void);		/* nobody talks on the bus, or nobody is there */

#endif /* __PLUG_H__ */
