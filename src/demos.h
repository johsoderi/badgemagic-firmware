#ifndef __DEMOS_H__
#define __DEMOS_H__

enum demo_id {
	DEMO_TEXT,
	DEMO_MANDEL,
	DEMO_FIRE,
	DEMO_PLASMA,
	DEMO_STARS,
	DEMO_LISSA,
	DEMO_AURORA,
	DEMO_LIFE,
	DEMO_MATRIX,
	DEMO_LAVA,
	DEMO_COUNT
};

/* Only one visual (MANDEL, FIRE or a demo) runs at a time, so they share
 * one scratch buffer and one bit-plane buffer instead of each owning RAM:
 * the badge has 32 KB, and the stack and the message heap need what's left. */
#include <stdint.h>
#define VIS_MEM_SIZE	728
extern uint32_t vis_mem[VIS_MEM_SIZE / 4];

/* write one column of grey levels (0..15, top row first) straight into the
 * LED driver's bit planes; whole columns at a time, so a refresh can at most
 * mix old and new columns, never show a half-built one */
extern volatile uint16_t fb_grey[4][44];
/* brightness: every level goes through grey_lut[] (see main.c) */
extern uint8_t grey_lut[16];
void grey_lut_update(void);
static inline void vis_put_column(int x, const uint8_t *levels, int rows)
{
	uint16_t p0 = 0, p1 = 0, p2 = 0, p3 = 0;
	for (int y = 0; y < rows; y++) {
		uint8_t l = grey_lut[levels[y] & 15];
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

void demos_init(void);
void demos_start(int which);
void demos_stop(void);

#endif /* __DEMOS_H__ */
