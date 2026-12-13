/* Grey-level demos for the 11x44 badge.
 *
 * One runner, many effects. Each effect draws perceived brightness (0..255)
 * into acc[][]; the runner turns that into the badge's 16 linear on-time
 * levels with the perc[] table and hands the bit planes to the LED driver.
 * Every demo loops until any button is pressed.
 */
#include "demos.h"
#include "demos_tables.h"
#include "mandel.h"
#include "fire.h"
#include "leddrv.h"
#include "button.h"
#include "bmlist.h"
#if HW_KEY_COUNT == 4
#include "auxbtn.h"
#endif
#include "CH58xBLE_LIB.h"
#include "CH58x_common.h"
#include <string.h>

extern volatile int grey_active;
extern void return_to_menu(void);

#define W		LED_COLS
#define H		LED_ROWS
#define MS_TO_TMOS(ms)	((uint32_t)(ms) * 1000 / 625)
#define EVT_FRAME	(1 << 0)

static tmosTaskID demos_taskid = INVALID_TASK_ID;
uint32_t vis_mem[VIS_MEM_SIZE / 4];

/* layout of vis_mem for the demos: acc[] first, each demo's state after it */
static uint8_t (*const acc)[W] = (uint8_t (*)[W])vis_mem;	/* perceived brightness 0..255 */
#define DEMO_STATE ((uint8_t *)vis_mem + H * W)
static uint32_t t;		/* frame counter */
static uint32_t rng = 0x9E3779B9;

/* ------------------------------------------------------------- helpers */

static inline uint32_t rnd(void)
{
	rng ^= rng << 13;
	rng ^= rng >> 17;
	rng ^= rng << 5;
	return rng;
}

/* -127..127, a full turn is 256 */
static inline int isin(int a) { return sin8[a & 255]; }
static inline int icos(int a) { return sin8[(a + 64) & 255]; }

static inline int clamp255(int v) { return v < 0 ? 0 : (v > 255 ? 255 : v); }

static uint32_t isqrt(uint32_t v)
{
	uint32_t r = 0;
	for (uint32_t bit = 1u << 14; bit; bit >>= 2) {
		if (v >= r + bit) {
			v -= r + bit;
			r = (r >> 1) + bit;
		} else {
			r >>= 1;
		}
	}
	return r;
}

/* keep/256 of every pixel: trails and afterglow */
static void fade(int keep)
{
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++)
			acc[y][x] = (acc[y][x] * keep) >> 8;
}

static inline void add_px(int x, int y, int v)
{
	if (x < 0 || x >= W || y < 0 || y >= H || v <= 0)
		return;
	int s = acc[y][x] + v;
	acc[y][x] = s > 255 ? 255 : s;
}

/* draw a point at a sub-pixel position (1/256 px), shared over 4 pixels */
static void splat(int32_t fx, int32_t fy, int v)
{
	int x = fx >> 8, y = fy >> 8;
	int ax = fx & 255, ay = fy & 255;
	add_px(x,     y,     (v * (256 - ax) * (256 - ay)) >> 16);
	add_px(x + 1, y,     (v * ax * (256 - ay)) >> 16);
	add_px(x,     y + 1, (v * (256 - ax) * ay) >> 16);
	add_px(x + 1, y + 1, (v * ax * ay) >> 16);
}

/* ------------------------------------------------------------- plasma */

static void plasma_frame(void)
{
	int cx = 22 + isin(t) / 8;		/* a slowly wandering ring centre */
	int cy = 5 + isin(t * 2 + 64) / 32;
	for (int y = 0; y < H; y++) {
		for (int x = 0; x < W; x++) {
			int dx = x - cx, dy = (y - cy) * 2;
			int d = isqrt((dx * dx + dy * dy) * 64);	/* 1/8 px */
			int v = isin(x * 15 + t * 3)
			      + isin(y * 34 - t * 2)
			      + isin(x * 8 + y * 19 + t * 4)
			      + isin(d * 3 - t * 5);
			/* squaring the wave keeps dark gaps between the bright bands */
			int w = isin((v >> 1) + t * 2) + 128;
			acc[y][x] = (w * w) >> 8;
		}
	}
}

/* ------------------------------------------------------------- starfield */

#define NSTARS 40
#define STAR_ZFAR 2048
struct star { int16_t x, y; int16_t z; };
#define stars ((struct star *)DEMO_STATE)

static void star_reset(int i, int anywhere)
{
	stars[i].x = (int)(rnd() % 6000) - 3000;
	stars[i].y = (int)(rnd() % 1100) - 550;	/* a flat slab: the display is wide */
	stars[i].z = anywhere ? 150 + rnd() % (STAR_ZFAR - 150) : STAR_ZFAR;
}

static void stars_init(void)
{
	for (int i = 0; i < NSTARS; i++)
		star_reset(i, 1);
}

static void stars_frame(void)
{
	fade(150);	/* streaks behind the fast near stars */
	for (int i = 0; i < NSTARS; i++) {
		int32_t z0 = stars[i].z;
		stars[i].z -= 36;
		if (stars[i].z < 80) {
			star_reset(i, 0);
			continue;
		}
		int32_t z1 = stars[i].z;
		int32_t x0 = (21 * 256 + 128) + (int32_t)stars[i].x * 1024 / z0;
		int32_t y0 = (5 * 256 + 128) + (int32_t)stars[i].y * 1024 / z0;
		int32_t x1 = (21 * 256 + 128) + (int32_t)stars[i].x * 1024 / z1;
		int32_t y1 = (5 * 256 + 128) + (int32_t)stars[i].y * 1024 / z1;
		if (x1 < -256 || x1 >= W * 256 || y1 < -256 || y1 >= H * 256) {
			star_reset(i, 0);
			continue;
		}
		int v = 255 - z1 * 230 / STAR_ZFAR;
		/* a streak from the last position to this one */
		for (int k = 1; k <= 4; k++)
			splat(x0 + (x1 - x0) * k / 4, y0 + (y1 - y0) * k / 4, v * k / 4);
	}
}

/* ------------------------------------------------------------- lissajous */

static const uint8_t liss_ratios[][2] = {
	{ 1, 2 }, { 3, 2 }, { 3, 4 }, { 5, 4 }, { 1, 3 }, { 2, 5 }, { 4, 3 },
};
#define LISS_COUNT (sizeof(liss_ratios) / sizeof(liss_ratios[0]))
#define LISS_FRAMES 700		/* about 20 s per figure */

static void liss_frame(void)
{
	const uint8_t *ab = liss_ratios[(t / LISS_FRAMES) % LISS_COUNT];
	int ph = t / 3;		/* slow phase drift: the figure seems to turn */
	fade(238);
	for (int k = 0; k < 8; k++) {
		uint32_t ang = t * 1800 + k * 225;	/* 65536 = one base turn */
		int ax = (ab[0] * ang) >> 8, ay = (ab[1] * ang) >> 8;
		int32_t x = (21 * 256 + 128) + isin(ax + ph) * (21 * 256) / 127;
		int32_t y = (5 * 256) + isin(ay) * (5 * 256) / 127;
		splat(x, y, 170);
	}
}

/* ------------------------------------------------------------- aurora */

static const uint8_t sky_stars[][2] = {
	{ 3, 9 }, { 11, 7 }, { 17, 10 }, { 26, 8 }, { 33, 10 }, { 40, 7 },
};

static void aurora_frame(void)
{
	for (int x = 0; x < W; x++) {
		/* lower edge of the curtain, in 1/256 rows */
		int base = 4 * 256 + isin(x * 5 + t * 2) * 256 / 90
				   + isin(x * 13 - t * 3) * 256 / 200;
		/* how bright this part of the curtain is, plus fine rays */
		int str = 140 + isin(x * 9 + t * 3) / 2 + isin(x * 4 - t * 2) / 2
			      + isin(x * 37 + t * 7) / 4;
		str = clamp255(str);
		for (int y = 0; y < H; y++) {
			int d = (y << 8) - base;	/* > 0: below the edge */
			int f;
			if (d > 0)
				f = 255 - d * 255 / 320;	/* sharp lower edge */
			else
				f = 255 + d * 255 / (6 * 256);	/* rays fade upward */
			acc[y][x] = (clamp255(f) * str) >> 8;
		}
	}
	for (unsigned i = 0; i < sizeof(sky_stars) / sizeof(sky_stars[0]); i++) {
		int tw = 70 + isin(t * 5 + i * 50) / 4;	/* twinkle */
		int x = sky_stars[i][0], y = sky_stars[i][1];
		if (acc[y][x] < tw)
			acc[y][x] = tw;
	}
}

/* ------------------------------------------------------------- life */

/* one bit per cell, one 64-bit word per row */
#define cells ((uint64_t *)DEMO_STATE)
#define cells_next (cells + H)
#define CELL(row, x) ((int)((cells[row] >> (x)) & 1))
static uint32_t life_hash[3];
static int life_gen, life_stale;

static void life_seed(void)
{
	for (int y = 0; y < H; y++) {
		cells[y] = 0;
		for (int x = 0; x < W; x++)
			if ((rnd() % 100) < 35)
				cells[y] |= (uint64_t)1 << x;
	}
	life_gen = 0;
	life_stale = 0;
}

static void life_init(void)
{
	life_seed();
}

static void life_step(void)
{
	uint32_t hsh = 2166136261u;
	int pop = 0;
	for (int y = 0; y < H; y++) {
		cells_next[y] = 0;
		for (int x = 0; x < W; x++) {
			int n = 0;
			for (int dy = -1; dy <= 1; dy++)
				for (int dx = -1; dx <= 1; dx++)
					if (dx || dy)
						n += CELL((y + dy + H) % H, (x + dx + W) % W);
			int alive = n == 3 || (n == 2 && CELL(y, x));
			if (alive)
				cells_next[y] |= (uint64_t)1 << x;
			pop += alive;
			hsh = (hsh ^ (alive * (y * W + x + 1))) * 16777619u;
		}
	}
	memcpy(cells, cells_next, H * sizeof(uint64_t));
	life_gen++;
	/* stuck in a still life or a short cycle, dead, or just old: reseed */
	if (hsh == life_hash[0] || hsh == life_hash[1] || hsh == life_hash[2])
		life_stale++;
	else
		life_stale = 0;
	life_hash[2] = life_hash[1];
	life_hash[1] = life_hash[0];
	life_hash[0] = hsh;
	if (pop == 0 || life_stale > 25 || life_gen > 900)
		life_seed();
}

static void life_frame(void)
{
	fade(190);			/* dead cells leave ghosts */
	if (t % 4 == 0)
		life_step();
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++)
			if (CELL(y, x))
				acc[y][x] = 255;
}

/* ------------------------------------------------------------- matrix rain */

struct drop { int16_t y; uint8_t speed; uint8_t on; };
#define drops ((struct drop *)DEMO_STATE)

static void matrix_init(void)
{
	memset(drops, 0, W * sizeof(struct drop));
}

static void matrix_frame(void)
{
	fade(226);
	for (int x = 0; x < W; x++) {
		if (!drops[x].on) {
			if (rnd() % 40 == 0) {
				drops[x].on = 1;
				drops[x].y = -(int)(rnd() % 512);
				drops[x].speed = 40 + rnd() % 90;	/* 1/256 rows a frame */
			}
			continue;
		}
		drops[x].y += drops[x].speed;
		int y = drops[x].y >> 8;
		if (y >= H + 4) {
			drops[x].on = 0;
			continue;
		}
		if (y >= 0 && y < H)
			acc[y][x] = 255;
	}
	/* "glyphs" changing in the trails */
	for (int i = 0; i < 6; i++) {
		int x = rnd() % W, y = rnd() % H;
		if (acc[y][x] > 40 && acc[y][x] < 220)
			acc[y][x] = clamp255(acc[y][x] + (int)(rnd() % 81) - 40);
	}
}

/* ------------------------------------------------------------- lava lamp */

#define NBALLS 5
/* positions in 1/16 px, radius squared in (1/16 px)^2 */
struct ball { int16_t x, y, vx, vy; int32_t r2; };
#define balls ((struct ball *)DEMO_STATE)

static void lava_init(void)
{
	for (int i = 0; i < NBALLS; i++) {
		int r = 32 + rnd() % 24;		/* 2..3.5 px */
		balls[i].r2 = r * r;
		balls[i].x = rnd() % (W * 16);
		balls[i].y = rnd() % (H * 16);
		balls[i].vx = (int)(rnd() % 9) - 4;
		balls[i].vy = (rnd() & 1) ? 3 + rnd() % 3 : -3 - (int)(rnd() % 3);
	}
}

static void lava_frame(void)
{
	for (int i = 0; i < NBALLS; i++) {
		balls[i].x += balls[i].vx;
		balls[i].y += balls[i].vy;
		if (balls[i].x < 0 || balls[i].x >= W * 16)
			balls[i].vx = -balls[i].vx;
		if (balls[i].y < -16 || balls[i].y >= H * 16 + 16)
			balls[i].vy = -balls[i].vy;
	}
	for (int y = 0; y < H; y++) {
		for (int x = 0; x < W; x++) {
			int32_t field = 0;	/* 256 = on the edge of a lone ball */
			for (int i = 0; i < NBALLS; i++) {
				int32_t dx = x * 16 + 8 - balls[i].x;
				int32_t dy = y * 16 + 8 - balls[i].y;
				field += (balls[i].r2 << 8) / (dx * dx + dy * dy + 64);
			}
			/* solid blobs with a soft glowing rim */
			int v = field >= 256 ? 255 : (field > 90 ? (field - 90) * 200 / 166 : 0);
			acc[y][x] = clamp255(v);
		}
	}
}

/* ------------------------------------------------------------- scrolling text */

/* Plays the badge's stored messages (the bitmaps from the Badge Magic app or
 * badgetool), one after another, gliding by 1/256 px per step. A pixel that
 * lies between two LEDs lights both in proportion; that is linear light, so
 * the eye sees the text sitting at the in-between position. */
#define TEXT_SPEED 96		/* 1/256 px per frame: ~13 px/s at 35 fps */

static bm_t *text_bm;
static int32_t text_pos;	/* 1/256 px; screen column 0 shows this column */

/* level L (linear on-time) as the smallest acc[] value that perc[] maps to L */
static const uint8_t lin_to_perc[16] = {
	0, 55, 90, 113, 132, 148, 162, 175, 187, 197, 208, 217, 226, 235, 244, 252
};

static int bm_has_pixels(bm_t *bm)
{
	if (!bm || !bm->buf)
		return 0;
	for (int i = 0; i < bm->width; i++)
		if (bm->buf[i] & 0x7ff)
			return 1;
	return 0;
}

static void text_next(int first)
{
	bm_t *head = bmlist_head();
	bm_t *bm = first ? head : (text_bm ? text_bm->next : head);
	/* the list is circular; look at most once round for a non-empty one */
	for (int i = 0; i < 16 && bm; i++) {
		if (bm_has_pixels(bm))
			break;
		bm = bm->next;
	}
	text_bm = bm_has_pixels(bm) ? bm : NULL;
	text_pos = -(int32_t)W * 256;	/* enter from the right */
}

static void text_init(void)
{
	text_bm = NULL;
	text_next(1);
}

static void text_frame(void)
{
	memset(acc, 0, H * W);
	if (!text_bm) {
		/* nothing stored: a slow dot so the demo is clearly running */
		splat((21 * 256) + isin(t * 2) * 20 * 256 / 127, 5 * 256, 200);
		return;
	}
	int width = text_bm->width;
	for (int col = 0; col < W; col++) {
		int32_t src = text_pos + col * 256;
		int sx = src >> 8, f = src & 255;
		uint16_t a = (sx >= 0 && sx < width) ? text_bm->buf[sx] : 0;
		uint16_t b = (sx + 1 >= 0 && sx + 1 < width) ? text_bm->buf[sx + 1] : 0;
		for (int y = 0; y < H; y++) {
			int on = (((a >> y) & 1) * (256 - f) + ((b >> y) & 1) * f);
			if (on)
				acc[y][col] = lin_to_perc[(on * 15 + 128) >> 8];
		}
	}
	text_pos += TEXT_SPEED;
	if (text_pos >= (int32_t)width * 256)
		text_next(0);
}

/* every demo's state must fit after acc[] in vis_mem */
_Static_assert(H * W + NSTARS * sizeof(struct star) <= VIS_MEM_SIZE, "stars");
_Static_assert(H * W + W * sizeof(struct drop) <= VIS_MEM_SIZE, "drops");
_Static_assert(H * W + NBALLS * sizeof(struct ball) <= VIS_MEM_SIZE, "balls");
_Static_assert(H * W + 2 * H * sizeof(uint64_t) <= VIS_MEM_SIZE, "life");
_Static_assert(W <= 64, "life rows are 64-bit words");

/* ------------------------------------------------------------- runner */

struct demo {
	void (*init)(void);
	void (*frame)(void);
	uint16_t ms;
	uint8_t own_output;	/* writes fb_grey itself (MANDEL, FIRE) */
};

/* same order as enum demo_id in demos.h */
static const struct demo demos[DEMO_COUNT] = {
	[DEMO_TEXT]   = { text_init,   text_frame,   28 },
	[DEMO_MANDEL] = { mandel_begin, mandel_frame, 40, 1 },
	[DEMO_FIRE]   = { fire_begin,  fire_frame,   45, 1 },
	[DEMO_PLASMA] = { NULL,        plasma_frame, 40 },
	[DEMO_STARS]  = { stars_init,  stars_frame,  30 },
	[DEMO_LISSA]  = { NULL,        liss_frame,   30 },
	[DEMO_AURORA] = { NULL,        aurora_frame, 50 },
	[DEMO_LIFE]   = { life_init,   life_frame,   40 },
	[DEMO_MATRIX] = { matrix_init, matrix_frame, 40 },
	[DEMO_LAVA]   = { lava_init,   lava_frame,   40 },
};

static int cur;

static void render(void)
{
	uint8_t col[H];
	for (int x = 0; x < W; x++) {
		for (int y = 0; y < H; y++)
			col[y] = perc[acc[y][x]];
		vis_put_column(x, col, H);
	}
	grey_active = 1;
}

static uint16_t demos_task(tmosTaskID id, uint16_t events)
{
	if (events & EVT_FRAME) {
		grey_lut_update();	/* follow the brightness setting */
		demos[cur].frame();
		t++;
		if (!demos[cur].own_output)
			render();
		tmos_start_task(demos_taskid, EVT_FRAME, MS_TO_TMOS(demos[cur].ms));
		return events ^ EVT_FRAME;
	}
	return 0;
}

void demos_stop(void)
{
	if (demos_taskid != INVALID_TASK_ID)
		tmos_stop_task(demos_taskid, EVT_FRAME);
	grey_active = 0;
}

static void demos_exit(void)
{
	demos_stop();
	return_to_menu();
}

void demos_init(void)
{
	demos_taskid = TMOS_ProcessEventRegister(demos_task);
}

void demos_start(int which)
{
	if (which < 0 || which >= DEMO_COUNT)
		return;
	cur = which;
	t = 0;

	uint16_t yr, mo, dy, hr, mn, sc;
	RTC_GetTime(&yr, &mo, &dy, &hr, &mn, &sc);
	rng ^= (uint32_t)(dy * 86400 + hr * 3600 + mn * 60 + sc) * 2654435761u;
	if (!rng)
		rng = 1;

	memset(vis_mem, 0, sizeof(vis_mem));
	if (demos[cur].init)
		demos[cur].init();

	/* any button ends it */
	btn_onOnePress(KEY1, demos_exit);
	btn_onOnePress(KEY2, demos_exit);
	btn_onLongPress(KEY1, demos_exit);
	btn_onLongPress(KEY2, demos_exit);
#if HW_KEY_COUNT == 4
	auxbtn_onOnePress(KEY3, demos_exit);
	auxbtn_onOnePress(KEY4, demos_exit);
#endif

	grey_lut_update();
	demos[cur].frame();
	if (!demos[cur].own_output)
		render();
	tmos_start_task(demos_taskid, EVT_FRAME, MS_TO_TMOS(demos[cur].ms));
}
