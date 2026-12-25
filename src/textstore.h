#ifndef __TEXTSTORE_H__
#define __TEXTSTORE_H__

#include <stdint.h>

/* 4 KB of code flash just below the clip library (userclip.h) for the
 * messages' texts, and 4 KB below that for the overlay's; the firmware ends
 * before them (badge.ld) */
#define TXT_ADDR 0x3F000
#define OVT_ADDR 0x3E000
#define TXT_SIZE 4096
#define TXT_MAX  (TXT_SIZE - 16)

/* ng misc 14 and 15, see textstore.c */
uint8_t slots_read_cmd(uint8_t *val, uint16_t len);
uint8_t texts_cmd(uint8_t *val, uint16_t len);
uint8_t ovtexts_cmd(uint8_t *val, uint16_t len);

/* the messages' texts from the firmware itself; 0 = stored */
int texts_put(const uint8_t *d, int len);

#endif
