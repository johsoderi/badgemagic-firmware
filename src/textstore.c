/* Reading the messages back, and the texts they were made from.
 *
 * The badge stores the 8 messages as pixels (the legacy format: a 64-byte
 * header, then the bitmaps), so reading them gives pictures, not words. An
 * app that sends text (badgetool, the web app) can also keep the text and
 * font here, with a checksum of each message's pixels: when they still
 * match on reading back, the app shows the text again; when another app has
 * changed the messages since, they don't, and the slot comes back as a
 * drawing. The badge doesn't look inside; the format is the apps'.
 *
 * ng misc 14 - read the messages: off u16, n u8 (up to 56)
 *   replies 'S' 'L' 'T' 0 status(int8), then the n bytes of the stored
 *   messages from off (EEPROM 0, where data_flatSave() puts them)
 *
 * ng misc 15 - the texts, first byte the step, answered 'T' 'X' 'T' step
 * status(int8) [+ data]:
 *  0 begin   len u16: erases the area (the old texts are gone from here on)
 *  1 data    off u16, then up to 128 bytes (a multiple of 4, at a multiple of 4)
 *  2 end     crc u32 (CRC-32 of all of it): checked, then the header written
 *  3 read    off u16, n u8 (up to 56): the bytes
 *  4 info    status 0 = there are texts (1 = none), then len u16, crc u32
 *  5 clear
 *
 * Kept in its own 4 KB of code flash just below the uploaded clip (the
 * firmware itself is limited to 380 KB, see badge.ld), apart from the
 * messages, so no other app can overwrite it by mistake. Runs in the USB
 * interrupt like userclip.c, with the LEDs paused round each flash operation.
 */
#include "textstore.h"
#include "leddrv.h"
#include "ngctrl.h"
#include "CH58x_common.h"
#include <string.h>

#define MAGIC 0x54585442	/* "BTXT" */
#define HDR   16
#define MSG_MAX 0x7C00		/* the messages end before the config */

struct txt_hdr {
	uint32_t magic, len, crc, pad;
};

static int up_active;
static uint16_t up_len;
extern uint32_t flash_wbuf[32];	/* userclip.c's: never both at once */
#define wbuf flash_wbuf

static const struct txt_hdr *hdr(void)
{
	return (const struct txt_hdr *)TXT_ADDR;
}

static int txt_valid(void)
{
	const struct txt_hdr *h = hdr();
	return h->magic == MAGIC && h->len && h->len <= TXT_MAX;
}

static int erase(void)
{
	uint32_t irq;
	leds_pause();
	SYS_DisableAllIrq(&irq);
	int r = FLASH_ROM_ERASE(TXT_ADDR, TXT_SIZE);
	SYS_RecoverIrq(irq);
	leds_resume();
	return r;
}

static int write(uint32_t addr, const void *src, int n)
{
	uint32_t irq;
	memcpy(wbuf, src, n);
	leds_pause();
	SYS_DisableAllIrq(&irq);
	int r = FLASH_ROM_WRITE(addr, wbuf, n);
	SYS_RecoverIrq(irq);
	leds_resume();
	return r;
}

static uint32_t crc32(const uint8_t *p, uint32_t n)
{
	uint32_t c = 0xFFFFFFFF;
	while (n--) {
		c ^= *p++;
		for (int k = 0; k < 8; k++)
			c = (c >> 1) ^ (0xEDB88320 & -(c & 1));
	}
	return ~c;
}

static uint16_t u16(const uint8_t *p)
{
	return p[0] | p[1] << 8;
}

static void reply(const char *tag, uint8_t step, int8_t st, const void *d, int n)
{
	uint8_t r[64] = { tag[0], tag[1], tag[2], step, (uint8_t)st };
	if (d && n > 0)
		memcpy(r + 5, d, n > 59 ? 59 : n);
	ng_send_reply(r, sizeof(r));
}

uint8_t slots_read_cmd(uint8_t *val, uint16_t len)
{
	uint32_t *buf = flash_wbuf;	/* 56 bytes, aligned for EEPROM_READ */
	if (len < 3) {
		reply("SLT", 0, -2, NULL, 0);
		return -2;
	}
	uint16_t off = u16(val);
	int n = val[2] > 56 ? 56 : val[2];
	if (off + n > MSG_MAX) {
		reply("SLT", 0, -1, NULL, 0);
		return -1;
	}
	EEPROM_READ(off, buf, n);
	reply("SLT", 0, 0, buf, n);
	return 0;
}

uint8_t texts_cmd(uint8_t *val, uint16_t len)
{
	if (len < 1)
		return -2;
	uint8_t step = val[0];
	const uint8_t *v = val + 1;
	len--;
	int8_t st = 0;
	switch (step) {
	case 0:			/* begin */
		if (len < 2) { st = -2; break; }
		up_len = u16(v);
		if (!up_len || up_len > TXT_MAX) { st = -1; break; }
		up_active = 0;
		if (erase()) { st = -3; break; }
		up_active = 1;
		break;
	case 1: {		/* data */
		if (!up_active) { st = -4; break; }
		if (len < 2) { st = -2; break; }
		uint16_t off = u16(v);
		int n = len - 2;
		if ((off & 3) || (n & 3) || n > (int)sizeof(wbuf)
		    || off + n > ((up_len + 3) & ~3u)) { st = -1; break; }
		if (n && write(TXT_ADDR + HDR + off, v + 2, n))
			st = -3;
		break;
	}
	case 2: {		/* end */
		if (!up_active) { st = -4; break; }
		if (len < 4) { st = -2; break; }
		up_active = 0;
		uint32_t crc = v[0] | v[1] << 8 | v[2] << 16 | (uint32_t)v[3] << 24;
		if (crc32((const uint8_t *)TXT_ADDR + HDR, up_len) != crc) { st = -5; break; }
		struct txt_hdr h = { MAGIC, up_len, crc, 0 };
		if (write(TXT_ADDR, &h, sizeof(h)) || !txt_valid())
			st = -3;
		break;
	}
	case 3: {		/* read */
		if (len < 3) { st = -2; break; }
		uint16_t off = u16(v);
		int n = v[2] > 56 ? 56 : v[2];
		if (!txt_valid()) { st = 1; break; }
		if (off + n > hdr()->len) { st = -1; break; }
		reply("TXT", 3, 0, (const uint8_t *)TXT_ADDR + HDR + off, n);
		return 0;
	}
	case 4: {		/* info */
		uint8_t d[6] = { 0 };
		if (txt_valid()) {
			d[0] = hdr()->len;
			d[1] = hdr()->len >> 8;
			memcpy(d + 2, &hdr()->crc, 4);
		}
		reply("TXT", 4, txt_valid() ? 0 : 1, d, sizeof(d));
		return 0;
	}
	case 5:			/* clear */
		up_active = 0;
		st = erase() ? -3 : 0;
		break;
	default:
		st = -1;
	}
	reply("TXT", step, st, NULL, 0);
	return st;
}
