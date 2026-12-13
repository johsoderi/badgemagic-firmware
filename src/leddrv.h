#ifndef __LEDDRV_H__
#define __LEDDRV_H__

#include "CH58x_common.h"

#define LED_COLS 44
#define LED_ROWS 11

#define BRIGHTNESS_LEVELS   (4)

void led_init();
void leds_releaseall();

/* An EEPROM erase/write stalls the LED timer for milliseconds, and the column
 * that happens to be lit then glows as a bright blip. Wrap flash writes in
 * leds_pause()/leds_resume(): the matrix goes dark for that moment instead. */
extern volatile int leds_paused;
void leds_pause();
void leds_resume();
void led_write2dcol(int dcol, uint16_t col1_val, uint16_t col2_val);
void led_write2row_raw(int row, int which_half, uint32_t val);

#endif /* __LEDDRV_H__ */
