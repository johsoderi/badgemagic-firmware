#ifndef __DEMOS_H__
#define __DEMOS_H__

enum demo_id {
	DEMO_TXT_GLIDE,	/* text styles: the stored messages */
	DEMO_TXT_WAVE,
	DEMO_TXT_SHINE,
	DEMO_TXT_GLITCH,
	DEMO_TXT_BURN,
	DEMO_TXT_DECODE,
	DEMO_TXT_TYPE,
	DEMO_TXT_PULSE,
	DEMO_TXT_FADE,
	DEMO_MANDEL,
	DEMO_FIRE,
	DEMO_STARS,
	DEMO_LISSA,
	DEMO_LIFE,
	DEMO_MATRIX,
	DEMO_LAVA,
	DEMO_VIDEO,	/* the clip chosen with demos_start_clip() */
	DEMO_COUNT
};

/* Only one visual (MANDEL, FIRE or a demo) runs at a time, so they share
 * one scratch buffer and one bit-plane buffer instead of each owning RAM:
 * the badge has 32 KB, and the stack and the message heap need what's left. */
#include <stdint.h>
#define VIS_MEM_SIZE	1240	/* text styles: acc + cov + state */
extern uint32_t vis_mem[VIS_MEM_SIZE / 4];

/* write one column of grey levels (0..15, top row first) straight into the
 * LED driver's bit planes; whole columns at a time, so a refresh can at most
 * mix old and new columns, never show a half-built one */
extern volatile uint16_t fb_grey[4][44];
/* brightness: every level goes through grey_lut[] (see main.c) */
extern uint8_t grey_lut[16];
void grey_lut_update(void);
/* The overlay (badgetool 'overlay', stored by main.c): pixels drawn at full
 * brightness over the demos and clips, where the app put it; KEY2 shows and
 * hides it */
#define OVERLAY_MAX_W 44
#define OVERLAY_BLOB_MAX 224
extern uint16_t overlay_cols[OVERLAY_MAX_W];	/* the item now shown, bit y = row y */
extern volatile uint8_t overlay_w, overlay_h;
extern volatile uint8_t overlay_on;		/* 0 = hidden */
extern int8_t overlay_x, overlay_y;
extern uint8_t overlay_outline;		/* dark ring round the pixels */
/* main.c keeps what badgetool sent (and saves it) */
extern uint8_t *const overlay_blob;
extern volatile uint8_t overlay_blob_len;
extern volatile uint8_t overlay_shown;	/* KEY2's on/off, kept over power-off */
void overlay_shown_save(void);
uint8_t overlay_set(const uint8_t *val, uint16_t len);
/* demos.c */
int overlay_blob_check(const uint8_t *b, int len);
void overlay_changed(void);	/* new content: redraw it if shown */

static inline void vis_put_column(int x, const uint8_t *levels, int rows)
{
	uint16_t p0 = 0, p1 = 0, p2 = 0, p3 = 0;
	uint16_t ov = 0, dark = 0;
	if (overlay_on) {
		/* overlay_x/y can put it partly off the screen, either side */
		int i = x - overlay_x, oy = overlay_y;
		if (i >= 0 && i < overlay_w)
			ov = oy >= 0 ? overlay_cols[i] << oy : overlay_cols[i] >> -oy;
		if (overlay_outline) {
			/* every pixel next to one of the overlay's (8 ways) */
			uint32_t m = 0;
			for (int j = i - 1; j <= i + 1; j++)
				if (j >= 0 && j < overlay_w)
					m |= overlay_cols[j];
			/* 4 spare bits at the bottom keep the rows just above
			 * the screen, so a row above it still darkens row 0 */
			int s = oy + 4;
			uint32_t d = s >= 0 ? m << s : m >> -s;
			d |= d << 1 | d >> 1;
			dark = (uint16_t)(d >> 4) & ~ov;
		}
	}
	for (int y = 0; y < rows; y++) {
		uint8_t l = grey_lut[(ov >> y) & 1 ? 15
				     : (dark >> y) & 1 ? 0 : levels[y] & 15];
		if (l & 1) p0 |= 1 << y;
		if (l & 2) p1 |= 1 << y;
		if (l & 4) p2 |= 1 << y;
		if (l & 8) p3 |= 1 << y;
	}
	fb_grey[0][x] = p0;
	fb_grey[1][x] = p1;
	fb_grey[2][x] = p2;
	fb_grey[3][x] = p3;
}

/* Video clips made with tools/mkclip.py live in src/clips/ (not in git).
 * Each one gets its own DEMOS entry; without any, there are none. */
struct video_clip {
	const uint8_t *data;
	uint16_t frames;
	uint16_t ms;
};
#if defined(__has_include)
#if __has_include("clips/index.h")
#include "clips/index.h"
#endif
#endif
#ifndef VIDEO_CLIP_COUNT
#define VIDEO_CLIP_COUNT 0
#endif


/* main.c: next of the 4 brightness levels, saved */
void cycle_brightness(void);
/* main.c: switch the badge off, like menu -> OFF */
void combo_off(void);
/* main.c: save the display mode to boot into */
enum { MODE_KIND_ANIMATION, MODE_KIND_DEMO, MODE_KIND_CLIP };
void remember_mode(int kind, int id);
void demos_start_clip(int clip);
int clips_count(void);		/* built-in + uploaded */
const char *clip_name(int i);
void demos_init(void);
void demos_start(int which);
void demos_stop(void);

#endif /* __DEMOS_H__ */
