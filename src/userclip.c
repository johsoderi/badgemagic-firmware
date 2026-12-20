/* The uploaded clip.
 *
 * ng misc 13, first byte the step, every step answered with one report
 *   'U' 'C' 'L' step status(int8)  [+ for step 4: the header]
 *  0 begin   len u32, frames u16, ms u16, name (up to 11 bytes, 0-padded to 12),
 *            optionally extra u16: how many of the len bytes at the end are
 *            the clock drawn over it (see demos.c), not frames
 *            erases the first block: the old clip is gone from here on
 *  1 data    offset u32, then up to 128 bytes (a multiple of 4, at a multiple of 4)
 *            each 4 KB block is erased the first time it is written to
 *  2 end     crc u32 (CRC-32 of all the data): checked against the flash,
 *            and only then is the header written - a half-done upload never
 *            shows up in the menu
 *  3 delete
 *  4 info    replies with the header (32 bytes) after the status
 *
 * Runs in the USB interrupt. Each flash operation pauses the LEDs (an erase
 * takes a few ms with interrupts off; the LED tick would leave a column lit
 * all that time) and is done with interrupts off.
 */
#include "userclip.h"
#include "leddrv.h"
#include "ngctrl.h"
#include "CH58x_common.h"
#include <string.h>

#define MAGIC 0x504C4355	/* "UCLP" */
#define BLOCK 4096

static volatile int valid = -1;		/* -1: not looked at yet */
static uint32_t up_len;
static uint16_t up_frames, up_ms, up_extra;
static char up_name[12];
static uint16_t erased;			/* blocks erased this upload, bit per 4 KB */
static int up_active;
uint32_t flash_wbuf[32];		/* 128 bytes a step, aligned for FLASH_ROM_WRITE;
					 * textstore.c shares it */
#define wbuf flash_wbuf

static const struct uclip_hdr *hdr_flash(void)
{
	return (const struct uclip_hdr *)UCLIP_ADDR;
}

int uclip_valid(void)
{
	if (valid < 0) {
		const struct uclip_hdr *h = hdr_flash();
		valid = h->magic == MAGIC && h->len && h->len <= UCLIP_MAX
			&& h->frames && h->ms >= 10 && h->ms <= 2000
			&& (h->extra == 0xFFFF ? 0 : h->extra) < h->len;
	}
	return valid;
}

const struct uclip_hdr *uclip_header(void)
{
	return uclip_valid() ? hdr_flash() : NULL;
}

const uint8_t *uclip_data(void)
{
	return (const uint8_t *)(UCLIP_ADDR + UCLIP_HDR);
}

const uint8_t *uclip_extra(int *len)
{
	const struct uclip_hdr *h = uclip_header();
	if (!h || !h->extra || h->extra == 0xFFFF) {
		*len = 0;
		return NULL;
	}
	*len = h->extra;
	return uclip_data() + h->len - h->extra;
}

static int flash_erase_block(int blk)
{
	uint32_t irq;
	leds_pause();
	SYS_DisableAllIrq(&irq);
	int r = FLASH_ROM_ERASE(UCLIP_ADDR + blk * BLOCK, BLOCK);
	SYS_RecoverIrq(irq);
	leds_resume();
	return r;
}

static int flash_write(uint32_t addr, const void *src, int n)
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

static void reply(uint8_t step, int8_t status, const void *extra, int n)
{
	uint8_t r[64] = { 'U', 'C', 'L', step, (uint8_t)status };
	if (extra && n > 0)
		memcpy(r + 5, extra, n > 59 ? 59 : n);
	ng_send_reply(r, sizeof(r));
}

static uint32_t u32(const uint8_t *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

static int8_t begin(const uint8_t *v, uint16_t len)
{
	if (len < 8)
		return -2;
	uint32_t n = u32(v);
	uint16_t frames = v[4] | v[5] << 8, ms = v[6] | v[7] << 8;
	if (!n || n > UCLIP_MAX || !frames || ms < 10 || ms > 2000)
		return -1;
	memset(up_name, 0, sizeof(up_name));
	for (int i = 0; i < 11 && 8 + i < len && v[8 + i]; i++)
		up_name[i] = v[8 + i];
	up_extra = len >= 22 ? v[20] | v[21] << 8 : 0;
	if (up_extra >= n)
		return -1;
	valid = 0;		/* the old one is going */
	erased = 0;
	if (flash_erase_block(0))
		return -3;
	erased = 1;
	up_len = n;
	up_frames = frames;
	up_ms = ms;
	up_active = 1;
	return 0;
}

static int8_t data(const uint8_t *v, uint16_t len)
{
	if (!up_active)
		return -4;
	if (len < 4)
		return -2;
	uint32_t off = u32(v);
	int n = len - 4;
	if ((off & 3) || (n & 3) || n > (int)sizeof(wbuf) || off + n > ((up_len + 3) & ~3u))
		return -1;
	uint32_t a = UCLIP_HDR + off;
	for (int blk = a / BLOCK; blk <= (int)((a + n - 1) / BLOCK); blk++)
		if (!(erased & (1 << blk))) {
			if (flash_erase_block(blk))
				return -3;
			erased |= 1 << blk;
		}
	if (n && flash_write(UCLIP_ADDR + a, v + 4, n))
		return -3;
	return 0;
}

static int8_t end(const uint8_t *v, uint16_t len)
{
	if (!up_active)
		return -4;
	if (len < 4)
		return -2;
	up_active = 0;
	uint32_t crc = u32(v);
	if (crc32(uclip_data(), up_len) != crc)
		return -5;
	struct uclip_hdr h = { MAGIC, up_len, crc, up_frames, up_ms, { 0 }, up_extra, 0 };
	memcpy(h.name, up_name, sizeof(h.name));
	if (flash_write(UCLIP_ADDR, &h, sizeof(h)))
		return -3;
	valid = -1;
	return uclip_valid() ? 0 : -3;
}

uint8_t uclip_cmd(uint8_t *val, uint16_t len)
{
	if (len < 1)
		return -2;
	uint8_t step = val[0];
	int8_t st;
	switch (step) {
	case 0: st = begin(val + 1, len - 1); break;
	case 1: st = data(val + 1, len - 1); break;
	case 2: st = end(val + 1, len - 1); break;
	case 3:
		up_active = 0;
		valid = 0;
		st = flash_erase_block(0) ? -3 : 0;
		break;
	case 4:
		reply(4, uclip_valid() ? 0 : 1, hdr_flash(), UCLIP_HDR);
		return 0;
	default:
		st = -1;
	}
	reply(step, st, NULL, 0);
	return st;
}
