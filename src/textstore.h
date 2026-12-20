#ifndef __TEXTSTORE_H__
#define __TEXTSTORE_H__

#include <stdint.h>

/* 4 KB of code flash just below the uploaded clip (userclip.h); the
 * firmware ends before it (badge.ld) */
#define TXT_ADDR 0x5F000
#define TXT_SIZE 4096
#define TXT_MAX  (TXT_SIZE - 16)

/* ng misc 14 and 15, see textstore.c */
uint8_t slots_read_cmd(uint8_t *val, uint16_t len);
uint8_t texts_cmd(uint8_t *val, uint16_t len);

#endif
