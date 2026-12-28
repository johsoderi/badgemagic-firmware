/* Grey-level demos for the 11x44 badge.
 *
 * One runner, many effects. Each effect draws perceived brightness (0..255)
 * into acc[][]; the runner turns that into the badge's 16 levels, which are
 * even steps for the eye, and hands the bit planes to the LED driver.
 * Every demo loops until any button is pressed.
 */
#include "demos.h"
#include "demos_tables.h"
#include "mandel.h"
#include "fire.h"
#include "leddrv.h"
#include "button.h"
#include "bmlist.h"
#include "data.h"
#include "rtc.h"
#include "script.h"
#include "userclip.h"
#include "playlist.h"
#include "pet.h"
#include "plug.h"
#if HW_KEY_COUNT == 4
#include "auxbtn.h"
#endif
#include "CH58xBLE_LIB.h"
#include "CH58x_common.h"
#include <string.h>

extern void return_to_menu(void);
extern void return_to_list(int shows);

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
int vis_sin(int a) { return isin(a); }
static inline int icos(int a) { return sin8[(a + 64) & 255]; }

static inline int clamp255(int v) { return v < 0 ? 0 : (v > 255 ? 255 : v); }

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

/* ------------------------------------------------------------- text styles */

/* All styles play the badge's stored messages (the bitmaps from the Badge
 * Magic app or badgetool). Scrolling styles run them one after another with
 * a gap between, in 1/256 px steps: a pixel between two LEDs lights both in
 * proportion (linear light), so the eye sees it at the in-between position.
 * Still styles show a message centred, one screenful (page) at a time,
 * breaking long ones between letters. */
#define TEXT_GAP 24		/* blank px between scrolling messages, ~4 spaces */

/* Each message keeps the speed it was uploaded with (0-7, the app's speed
 * slider or badgetool --speed). Scrolling goes exactly as fast as the
 * normal animations: one pixel every 200 ms * (8 - speed) / 8, so 5 px/s at
 * 0, 10 at 4 (the default) and 40 at 7. In the styles that stand still the
 * speed sets the pace of the effect instead, 4 being normal, by the same
 * ratio: half pace at 0, four times at 7. */
static int msg_level(bm_t *bm)
{
	return bm ? LEGACY_GET_SPEED(bm->modes) & 7 : 4;
}

/* scroll step in 1/256 px per frame of frame_ms */
static int msg_step(bm_t *bm, int frame_ms)
{
	/* px/s = 40 / (8 - level) */
	return 256 * 40 * frame_ms / (1000 * (8 - msg_level(bm)));
}

/* effect pace, 256 = normal */
static int msg_tempo(bm_t *bm)
{
	return 1024 / (8 - msg_level(bm));
}

/* vis_mem for the text styles: acc[] (perceived), then cov[] (how much of
 * each LED the text covers, linear 0..255), then a style's own state */
#define cov	((uint8_t (*)[W])((uint8_t *)vis_mem + H * W))
#define TFX_STATE ((uint8_t *)vis_mem + 2 * H * W)

/* linear coverage -> perceived brightness (gamma 2: close to the levels' 2.2) */
static uint8_t cov_to_perc(int c)
{
	uint32_t v = (uint32_t)c * 255, r = 0;
	for (uint32_t bit = 1u << 14; bit; bit >>= 2) {
		if (v >= r + bit) { v -= r + bit; r = (r >> 1) + bit; }
		else r >>= 1;
	}
	return r;
}

static inline uint16_t bm_col(bm_t *bm, int x)
{
	return (bm && x >= 0 && x < bm->width) ? bm->buf[x] & 0x7ff : 0;
}

/* the lit columns of a message: first one and how many up to the last */
static int bm_span(bm_t *bm, int *start)
{
	int a = -1, b = -1;
	if (bm && bm->buf)
		for (int i = 0; i < bm->width; i++)
			if (bm_col(bm, i)) {
				if (a < 0) a = i;
				b = i;
			}
	*start = a < 0 ? 0 : a;
	return a < 0 ? 0 : b - a + 1;
}

/* the next message with something in it (the list is circular) */
static bm_t *msg_after(bm_t *bm)
{
	bm_t *m = bm ? bm->next : bmlist_head();
	for (int i = 0; i < 16 && m; i++, m = m->next) {
		int s;
		if (bm_span(m, &s))
			return m;
	}
	return NULL;
}

/* nothing stored: a slow dot so the style is clearly running */
static int text_missing(bm_t *bm)
{
	if (bm)
		return 0;
	memset(acc, 0, H * W);
	splat((21 * 256) + isin(t * 2) * 20 * 256 / 127, 5 * 256, 200);
	return 1;
}

static inline void cov_to_acc(void)
{
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++)
			acc[y][x] = cov_to_perc(cov[y][x]);
}

/* ---- scrolling: a strip of message A, the gap, then message B. text_pos
 * is where screen column 0 is on the strip. When B reaches the left edge
 * it becomes A. */
static bm_t *text_bm, *text_nb;
static int text_s, text_len, nb_s, nb_len;
static int32_t text_pos;
static int text_ms = 28;		/* the style's frame time */
static int text_speed;			/* this message's step, 1/256 px */
static int text_new;			/* set when a message (re)starts */
static int (*text_chain)(bm_t *next);	/* may B follow A? NULL: always */

static void text_pick_next(void)
{
	text_nb = msg_after(text_bm);
	if (text_nb && text_chain && !text_chain(text_nb))
		text_nb = NULL;
	nb_len = bm_span(text_nb, &nb_s);
}

static void text_set(bm_t *bm)
{
	text_bm = bm;
	text_len = bm_span(bm, &text_s);
	text_speed = msg_step(bm, text_ms);
	text_new = 1;
	text_pick_next();
}

static inline uint16_t strip_col(int x)
{
	if (x >= 0 && x < text_len)
		return bm_col(text_bm, text_s + x);
	x -= text_len + TEXT_GAP;
	if (text_nb && x >= 0 && x < nb_len)
		return bm_col(text_nb, nb_s + x);
	return 0;
}

/* fill dst with the strip's coverage as it sits at text_pos */
static void text_cover_into(uint8_t (*dst)[W])
{
	for (int col = 0; col < W; col++) {
		int32_t src = text_pos + col * 256;
		int sx = src >> 8, f = src & 255;
		uint16_t a = strip_col(sx), b = strip_col(sx + 1);
		for (int y = 0; y < H; y++)
			dst[y][col] = (((a >> y) & 1) * (256 - f) + ((b >> y) & 1) * f) * 255 >> 8;
	}
}

static void text_cover(void) { text_cover_into(cov); }

static void text_step(void)
{
	if (!text_bm)
		return;
	text_pos += text_speed;
	if (text_nb) {
		int32_t hand = (int32_t)(text_len + TEXT_GAP) * 256;
		if (text_pos >= hand) {
			text_pos -= hand;
			text_set(text_nb);
		}
	} else if (text_pos >= (int32_t)text_len * 256) {
		/* nothing to follow: the next one comes in from the right */
		text_set(msg_after(text_bm));
		text_pos = -(int32_t)W * 256;
	}
}

static void text_init_common(int frame_ms)
{
	text_ms = frame_ms;
	text_chain = NULL;
	text_set(msg_after(NULL));
	text_pos = -(int32_t)W * 256;	/* the first one enters from the right */
}

/* ---- still pages: a screenful of a message, cut between letters */
struct page { bm_t *bm; int16_t s, len; };
static struct page pg, pg2;

/* the page starting at or after column 'from'; 0 if the message is done */
static int page_from(struct page *p, bm_t *bm, int from)
{
	int s = from;
	while (s < bm->width && !bm_col(bm, s))
		s++;
	if (s >= bm->width)
		return 0;
	/* the furthest word end that still fits (3+ blank columns after it, or
	 * the end of the message), else the furthest letter end */
	int end = s, word = -1;
	for (int i = s; i < s + W && i < bm->width; i++) {
		if (!bm_col(bm, i) || bm_col(bm, i + 1))
			continue;
		end = i;
		if (i + 1 >= bm->width || (!bm_col(bm, i + 2) && !bm_col(bm, i + 3)))
			word = i;
	}
	if (word >= 0)
		end = word;
	else if (end == s && bm_col(bm, s + 1))	/* no break at all: cut */
		end = s + W - 1;
	p->bm = bm; p->s = s; p->len = end - s + 1;
	return 1;
}

static void page_first(struct page *p, bm_t *bm)
{
	if (!bm || !page_from(p, bm, 0))
		p->bm = NULL;
}

/* the page after p: the rest of its message, or the next message */
static void page_next(struct page *dst, const struct page *p)
{
	if (p->bm && page_from(dst, p->bm, p->s + p->len))
		return;
	page_first(dst, msg_after(p->bm));
}

/* the page's columns, centred on the screen */
static inline uint16_t page_col(const struct page *p, int x)
{
	int i = x - (W - p->len) / 2;
	return (i >= 0 && i < p->len) ? bm_col(p->bm, p->s + i) : 0;
}

static void page_cover_into(uint8_t (*dst)[W], const struct page *p)
{
	for (int x = 0; x < W; x++) {
		uint16_t c = page_col(p, x);
		for (int y = 0; y < H; y++)
			dst[y][x] = (c >> y) & 1 ? 255 : 0;
	}
}

static void pages_init(void)
{
	page_first(&pg, msg_after(NULL));
}

/* ---- still if it fits: a message no wider than the screen stays centred
 * for a while, then the next comes; longer ones scroll as usual (and are
 * then followed on directly only by other long ones) */
#define STILL_HOLD 220		/* frames at normal pace, ~6 s */
static int still_hold;		/* 1/256 frames */

static int msg_scrolls(bm_t *bm)
{
	int s;
	return bm_span(bm, &s) > W;
}

static void still_cover_into(uint8_t (*dst)[W])
{
	int off = (W - text_len) / 2;
	for (int x = 0; x < W; x++) {
		int i = x - off;
		uint16_t c = (i >= 0 && i < text_len) ? bm_col(text_bm, text_s + i) : 0;
		for (int y = 0; y < H; y++)
			dst[y][x] = (c >> y) & 1 ? 255 : 0;
	}
}

/* after the frame: count the hold down (still) or scroll on */
static void still_or_scroll(int still, int tempo)
{
	if (text_new) {
		text_new = 0;
		still_hold = STILL_HOLD << 8;
	}
	if (!still) {
		text_step();
	} else if ((still_hold -= tempo) <= 0) {
		bm_t *next = msg_after(text_bm);
		if (next != text_bm) {
			text_set(next);
			text_pos = -(int32_t)W * 256;	/* a long one enters */
		} else {
			still_hold = STILL_HOLD << 8;	/* only one: stay */
		}
	}
}

static void still_init(int frame_ms)
{
	text_init_common(frame_ms);
	text_chain = msg_scrolls;
	text_pick_next();
}

/* --- GLIDE: plain sub-pixel scroll */
static void glide_init(void) { text_init_common(28); }

static void glide_frame(void)
{
	if (text_missing(text_bm)) return;
	text_cover();
	cov_to_acc();
	text_step();
}

/* --- SHINE: a slanted band of light sweeps across the letters */
#define SHINE_PERIOD 170	/* frames between sweeps, ~5 s */

static uint32_t sh_ph;	/* 1/256 frames */

static void shine_init(void) { still_init(28); sh_ph = 0; }

static void shine_frame(void)
{
	if (text_missing(text_bm)) return;
	int still = text_len <= W;
	int tempo = still ? msg_tempo(text_bm) : 256;	/* still: speed = pace */
	if (still)
		still_cover_into(cov);
	else
		text_cover();
	sh_ph += tempo;
	/* band centre in 1/16 px, from off the left edge to off the right */
	int span = (W + 24) * 16;
	int s = (int)(((sh_ph >> 8) % SHINE_PERIOD) * span / SHINE_PERIOD) - 12 * 16;
	for (int y = 0; y < H; y++) {
		for (int x = 0; x < W; x++) {
			int p = cov_to_perc(cov[y][x]);
			if (!p) { acc[y][x] = 0; continue; }
			int d = x * 16 - s + (y - 5) * 9;	/* slant */
			if (d < 0) d = -d;
			int boost = d < 40 ? 255 - d * 255 / 40 : 0;	/* 2.5 px half width */
			/* letters at ~55 % between sweeps, full where the band is */
			acc[y][x] = p * (140 + (115 * boost >> 8)) >> 8;
		}
	}
	still_or_scroll(still, tempo);
}

/* --- WAVE: the text bobs in a travelling sine wave, smooth vertically */
static void wave_init(void) { text_init_common(28); }

static void wave_frame(void)
{
	if (text_missing(text_bm)) return;
	text_cover();
	for (int x = 0; x < W; x++) {
		/* offset in 1/256 rows, 1.25 rows peak */
		int dy = isin(x * 11 - t * 7) * 320 / 127;
		for (int y = 0; y < H; y++) {
			int32_t sy = (y << 8) - dy;		/* source row, 1/256 */
			int y0 = sy >> 8, fy = sy & 255;
			int a = (y0 >= 0 && y0 < H) ? cov[y0][x] : 0;
			int b = (y0 + 1 >= 0 && y0 + 1 < H) ? cov[y0 + 1][x] : 0;
			acc[y][x] = cov_to_perc((a * (256 - fy) + b * fy) >> 8);
		}
	}
	text_step();
}

/* --- GLITCH: a neon sign on the blink: glowing letters, a failing tube
 * that flickers and drops out, and bursts of tearing, stutter and noise */
static int gl_wait, gl_left, gl_band0, gl_band1, gl_shift;
static int fl_wait, fl_left;

static int gl_jolt;	/* still: whole-sign sideways jolt during a burst */

static void glitch_init(void)
{
	still_init(28);
	gl_wait = (30 + rnd() % 50) << 8;
	fl_wait = (20 + rnd() % 60) << 8;
	gl_left = fl_left = 0;
}

static void glitch_frame(void)
{
	if (text_missing(text_bm)) return;
	int still = text_len <= W;
	int tempo = still ? msg_tempo(text_bm) : 256;	/* still: speed = pace */

	/* the tube: a faint hum, and often a stuttering dropout */
	int tube = 232 + rnd() % 24;
	if (fl_left > 0) {
		fl_left--;
		if (rnd() & 1)
			tube = 30 + rnd() % 70;
	} else if ((fl_wait -= tempo) <= 0) {
		fl_left = 6 + rnd() % 14;
		fl_wait = (35 + rnd() % 90) << 8;	/* every 1-3.5 s */
	}

	/* tearing bursts */
	if (gl_left == 0 && (gl_wait -= tempo) <= 0) {
		gl_left = 5 + rnd() % 14;
		gl_wait = (30 + rnd() % 70) << 8;	/* every 1-3 s */
	}
	gl_jolt = 0;
	int glitching = gl_left > 0;
	if (glitching) {
		gl_left--;
		if (rnd() % 3 == 0) {			/* new tear */
			gl_band0 = rnd() % H;
			gl_band1 = gl_band0 + 1 + rnd() % 4;
			gl_shift = (int)(rnd() % 9) - 4;
		}
		if (rnd() % 4 == 0) {
			if (still)			/* jolt sideways */
				gl_jolt = (int)(rnd() % 5) - 2;
			else if (text_pos > 1024)	/* stutter back */
				text_pos -= 256 + rnd() % 512;
		}
	}

	if (still)
		still_cover_into(cov);
	else
		text_cover();
	int dim_row = glitching && (rnd() & 1) ? (int)(rnd() % H) : -1;
	for (int y = 0; y < H; y++) {
		int off = (glitching && y >= gl_band0 && y < gl_band1 ? gl_shift : 0) + gl_jolt;
		for (int x = 0; x < W; x++) {
			int sx = x + off;
			/* 3x3 glow (centre 4, sides 2, corners 1) round the core */
			int s = 0;
			for (int dy = -1; dy <= 1; dy++) {
				int yy = y + dy;
				if (yy < 0 || yy >= H) continue;
				for (int dx = -1; dx <= 1; dx++) {
					int xx = sx + dx;
					if (xx < 0 || xx >= W) continue;
					s += cov[yy][xx] * ((dx ? 1 : 2) * (dy ? 1 : 2));
				}
			}
			int halo = cov_to_perc(s >> 4) * 105 >> 8;
			int core = (sx >= 0 && sx < W) ? cov_to_perc(cov[y][sx]) : 0;
			int v = (core > halo ? core : halo) * tube >> 8;
			if (y == dim_row)
				v = v / 3 + ((rnd() & 7) == 0 ? 120 : 0);	/* scanline noise */
			acc[y][x] = clamp255(v);
		}
	}
	if (still || !glitching || rnd() % 3)
		still_or_scroll(still, tempo);
}

/* --- BURN: the letters are the fuel of a fire. A message that fits stays
 * centred, burning, for a while; a longer one scrolls through with the
 * flames hanging in the air behind it. */
#define BURN_HMAX 96
#define BURN_MS 28
#define burn_heat ((uint8_t (*)[W])cov)	/* H rows; the row below is cold */
static int burn_acc;	/* 1/256 frames */

static void burn_init(void)
{
	still_init(BURN_MS);
	memset(burn_heat, 0, H * W);
}

/* one step of the fire: the letters (coverage in acc) feed heat into the
 * pixels just below them, and all heat rises, cooling and drifting */
static void burn_step(void)
{
	for (int y = 0; y < H - 1; y++)
		for (int x = 0; x < W; x++)
			if (acc[y][x] > 100) {
				int h = BURN_HMAX * 3 / 4 + rnd() % (BURN_HMAX / 4 + 1);
				if (h > burn_heat[y + 1][x]) burn_heat[y + 1][x] = h;
			}
	for (int y = 0; y < H; y++) {
		for (int x = 0; x < W; x++) {
			uint32_t r = rnd();
			int sx = x + (int)((r >> 8) % 3) - 1;
			if (sx < 0) sx = 0;
			if (sx >= W) sx = W - 1;
			int below = y + 1 < H ? burn_heat[y + 1][sx] : 0;
			int h = below - (int)((r & 15) * 3 / 4) - 6;
			burn_heat[y][x] = h > 0 ? h : 0;
		}
	}
}

static void burn_frame(void)
{
	if (text_missing(text_bm)) return;
	int still = text_len <= W;
	if (still) {
		still_cover_into(acc);
	} else {
		text_cover_into(acc);	/* coverage, for now */
	}
	/* a still message burns at its own pace; a scrolling one's speed is
	 * already in the scrolling */
	int tempo = still ? msg_tempo(text_bm) : 256;
	burn_acc += tempo;
	for (int n = 0; burn_acc >= 256 && n < 4; n++, burn_acc -= 256)
		burn_step();
	if (burn_acc > 256)
		burn_acc = 0;
	/* flames from the heat (kept below full), the letters solid on top */
	for (int y = 0; y < H; y++) {
		for (int x = 0; x < W; x++) {
			int f = burn_heat[y][x] * 255 / BURN_HMAX;
			f = (f * f >> 8) * 190 >> 8;	/* hot cores, dim fringes */
			int l = cov_to_perc(acc[y][x]);
			acc[y][x] = l > f ? l : f;
		}
	}
	still_or_scroll(still, tempo);
}

/* --- DECODE: rain settles into a page of the message, holds, then
 * dissolves back into rain */
#define DC_RAIN		36	/* frames of plain rain */
#define DC_SETTLE	70	/* columns lock in during this */
#define DC_HOLD		110
#define DC_DISSOLVE	50

struct dcol { int16_t y; uint8_t speed, on, reveal, gone; };
#define dcols ((struct dcol *)TFX_STATE)
static int dc_timer;	/* 1/256 frames */

static void decode_page(void)
{
	for (int x = 0; x < W; x++) {
		dcols[x].reveal = rnd() % (DC_SETTLE - 10);
		dcols[x].gone = rnd() % (DC_DISSOLVE - 10);
	}
	dc_timer = 0;
}

static void decode_init(void)
{
	pages_init();
	memset(dcols, 0, W * sizeof(struct dcol));
	decode_page();
}

static void decode_frame(void)
{
	if (text_missing(pg.bm)) return;
	int tempo = msg_tempo(pg.bm);
	fade(255 - (55 * tempo >> 8 > 200 ? 200 : 55 * tempo >> 8));
	int now = dc_timer >> 8;
	int lit_from = DC_RAIN, lit_to = DC_RAIN + DC_SETTLE + DC_HOLD;
	for (int x = 0; x < W; x++) {
		struct dcol *c = &dcols[x];
		int shown = now >= lit_from + c->reveal &&
			    now < lit_to + c->gone;
		if (shown) {
			uint16_t bits = page_col(&pg, x);
			for (int y = 0; y < H; y++)
				if (bits & (1 << y))
					acc[y][x] = 255;
			c->on = 0;
			continue;
		}
		/* rain in this column */
		if (!c->on) {
			if (rnd() % 14 == 0) {
				c->on = 1;
				c->y = -(int)(rnd() % 512);
				c->speed = 70 + rnd() % 90;
			}
			continue;
		}
		c->y += c->speed * tempo >> 8;
		int y = c->y >> 8;
		if (y >= H + 3) { c->on = 0; continue; }
		if (y >= 0 && y < H) acc[y][x] = 255;
	}
	if ((dc_timer += tempo) >= (lit_to + DC_DISSOLVE) << 8) {
		struct page n;
		page_next(&n, &pg);
		pg = n;
		decode_page();
	}
}

/* --- TYPE: typed out letter by letter behind a blinking cursor, held,
 * then deleted again */
#define TY_HOLD 100		/* frames the full page is held, ~3 s */
static int ty_shown, ty_wait, ty_phase, ty_x0;	/* phase 0 type, 1 hold, 2 delete */

static void type_page(void)
{
	ty_shown = 0;
	ty_phase = 0;
	ty_wait = 25 << 8;
	ty_x0 = (W - pg.len) / 2;
}

static void type_init(void)
{
	pages_init();
	type_page();
}

/* end (exclusive, page column) of the next letter after column i */
static int letter_end(int i)
{
	while (i < pg.len && !bm_col(pg.bm, pg.s + i))
		i++;
	while (i < pg.len && bm_col(pg.bm, pg.s + i))
		i++;
	return i;
}

/* start of the letter that ends at or before column i (for deleting) */
static int letter_start(int i)
{
	while (i > 0 && !bm_col(pg.bm, pg.s + i - 1))
		i--;
	while (i > 0 && bm_col(pg.bm, pg.s + i - 1))
		i--;
	return i;
}

static void type_frame(void)
{
	if (text_missing(pg.bm)) return;
	memset(acc, 0, H * W);
	for (int i = 0; i < ty_shown; i++) {
		uint16_t c = bm_col(pg.bm, pg.s + i);
		for (int y = 0; y < H; y++)
			if ((c >> y) & 1)
				acc[y][ty_x0 + i] = 255;
	}
	/* cursor: steady while typing, blinking when idle */
	int cx = ty_x0 + ty_shown + (ty_shown ? 1 : 0);
	int on = ty_phase != 1 || (ty_wait / (16 << 8)) % 2 == 0;
	if (on && cx < W)
		for (int y = 1; y < H - 1; y++)
			acc[y][cx] = 160;

	if ((ty_wait -= msg_tempo(pg.bm) >> 0) > 0)
		return;
	switch (ty_phase) {
	case 0:
		ty_shown = letter_end(ty_shown);
		if (ty_shown >= pg.len) {
			ty_phase = 1;
			ty_wait = TY_HOLD << 8;
		} else {
			ty_wait = (3 + rnd() % 7) << 8;	/* uneven typing */
			if (!bm_col(pg.bm, pg.s + ty_shown))
				ty_wait += 2 << 8;
		}
		break;
	case 1:
		ty_phase = 2;
		ty_wait = 1 << 8;
		break;
	default:
		if (ty_shown > 0) {
			ty_shown = letter_start(ty_shown);
			ty_wait = 2 << 8;
		} else {
			struct page n;
			page_next(&n, &pg);
			pg = n;
			type_page();
		}
	}
}

/* --- PULSE: the text breathes in place */
#define PU_PERIOD 64		/* frames per breath at normal pace, ~1.8 s */
#define PU_BREATHS 3		/* per page */
static uint32_t pu_ph;		/* 1/256 frames */

static void pulse_init(void) { pages_init(); pu_ph = 0; }

static void pulse_frame(void)
{
	if (text_missing(pg.bm)) return;
	uint32_t before = pu_ph / (PU_PERIOD << 8);
	pu_ph += msg_tempo(pg.bm);
	uint32_t breath = pu_ph / (PU_PERIOD << 8);
	/* change page at the dark point between breaths */
	if (breath != before && breath % PU_BREATHS == 0) {
		struct page n;
		page_next(&n, &pg);
		pg = n;
	}
	int ph = (pu_ph >> 8) % PU_PERIOD;
	int b = 128 - icos(ph * 256 / PU_PERIOD);	/* 1..255 */
	int level = 50 + (b * 205 >> 8);		/* never fully dark */
	page_cover_into(cov, &pg);
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++)
			acc[y][x] = cov[y][x] ? level : 0;
}

/* --- FADE: each page holds, then melts into the next */
#define FA_HOLD 110		/* ~3 s */
#define FA_FADE 40		/* ~1.1 s */
static int fa_timer;	/* 1/256 frames */

static void fade_init(void)
{
	pages_init();
	page_next(&pg2, &pg);
	fa_timer = 0;
}

static void fadetext_frame(void)
{
	if (text_missing(pg.bm)) return;
	int now = fa_timer >> 8;
	int k = now > FA_HOLD ? (fa_timer - (FA_HOLD << 8)) / FA_FADE : 0;
	if (k > 256) k = 256;
	for (int x = 0; x < W; x++) {
		uint16_t a = page_col(&pg, x), b = page_col(&pg2, x);
		for (int y = 0; y < H; y++) {
			/* mix in linear light */
			int c = ((a >> y) & 1) * (256 - k) + ((b >> y) & 1) * k;
			acc[y][x] = cov_to_perc(c * 255 >> 8);
		}
	}
	if ((fa_timer += msg_tempo(pg.bm)) >= (FA_HOLD + FA_FADE) << 8) {
		pg = pg2;
		page_next(&pg2, &pg);
		fa_timer = 0;
	}
}

/* ------------------------------------------------------------- video clips */

/* Frames are stored as changes to the previous one (badgetool clip_encode()):
 * 0x00-0x7F skip byte+1 unchanged pixels; 0x80-0xFF (byte&0x7F)+1 new levels
 * follow, two per byte, high nibble first. The first frame is relative to
 * black, so looping is a reset. */
#define vid_lv ((uint8_t *)vis_mem)	/* current levels, row-major */
static int vid_id;			/* the clip's id, 0 = the built-in clock */
static const struct uclip_hdr *vid;	/* it, or NULL while it's gone */
#define SCRIPT_MS 20			/* a scripted clock is drawn this often */
static uint8_t vid_gen;			/* uclip_gen when it was looked up */
static int vid_gone;			/* removed for good: back to the menu */
static const uint8_t *vid_p, *vid_end;
static int vid_frame;

static void video_rewind(void)
{
	memset(vid_lv, 0, H * W);
	vid_p = (const uint8_t *)(vid + 1);
	vid_end = vid_p + uclip_frames_len(vid);
	vid_frame = 0;
}

/* An upload erases flash in the USB interrupt. A script is full of lengths to
 * follow, so nothing may change while it's read: a ms or so, the host retries. */
static uint32_t usb_hold(void)
{
	uint32_t was_on = PFIC_GetStatusIRQ(USB_IRQn);
	PFIC_DisableIRQ(USB_IRQn);
	return was_on;
}

static void usb_release(uint32_t was_on)
{
	if (was_on)
		PFIC_EnableIRQ(USB_IRQn);
}

static void clock_init(void);
static void video_init(void)
{
	uint32_t usb = usb_hold();
	vid_gone = 0;
	vid_gen = uclip_gen;
	vid = uclip_by_id(vid_id);
	memset(vid_lv, 0, H * W);
	if (vid)
		video_rewind();
	clock_init();
	usb_release(usb);
}

/* The clock over a clip (badgetool sprite --clock). badgetool
 * renders and turns the digits; here they are only placed. The extra block:
 *   version(1) bg fg nslots gw gh nglyphs sync
 *   nslots x (x, y, field)   field: 0-5 = hours tens/ones, minutes, seconds
 *   nglyphs x gw columns u16 LE (bit y = row y): the digits 0-9, then '-'
 * A digit's pixels go only where the frame shows the background level bg,
 * in fg: the sprite stays in front of it. Dashes while the time isn't to
 * be trusted (rtc.h).
 * sync: 0, or the clip is one loop of that many seconds that starts on the
 * clock's multiples of it (frame 0 at :00, :10, ... for 10): the frame shown
 * is picked from the time, not counted. */
static const uint8_t *clk;	/* NULL: no clock */
static uint8_t clk_sync;
static const uint8_t *scr;	/* a script instead of frames (script.h), or NULL */
static int32_t scr_press = -1;	/* ms of the day the button was pressed */
static uint8_t scr_button;		/* it has an 'on press' */

static const uint8_t *clk_slots, *clk_glyphs;

static void clock_init(void)
{
	int n = vid ? vid->extra : 0;
	clk = NULL;
	clk_sync = 0;
	scr = NULL;
	scr_button = 0;
	if (n < 8)
		return;
	const uint8_t *e = (const uint8_t *)(vid + 1) + uclip_frames_len(vid);
	if (e[0] == 2 && script_check(e, n)) {
		scr = e;
		scr_button = script_has_press(e);
	}
	if (e[0] != 1)
		return;
	clk_sync = e[7];
	int ns = e[3], gw = e[4], gh = e[5], ng = e[6];
	if (!ns)
		return;		/* just the sync */
	if (!gw || !gh || gh > 16 || ng < 10 || 8 + ns * 3 + ng * gw * 2 > n)
		return;
	for (int i = 0; i < ns; i++) {
		const uint8_t *s = e + 8 + i * 3;
		if (s[0] + gw > W || s[1] + gh > H || s[2] > 5)
			return;
	}
	clk_slots = e + 8;
	clk_glyphs = clk_slots + ns * 3;
	clk = e;
}

/* the clock's pixels for this frame, per column */
static void clock_mask(uint16_t *mask)
{
	uint16_t yr, mo, dy, hh, mm, ss;
	rtc_get_time(&yr, &mo, &dy, &hh, &mm, &ss);
	int digit[6] = { hh / 10, hh % 10, mm / 10, mm % 10, ss / 10, ss % 10 };
	int dashes = rtc_time_quality() < RTC_Q_ESTIMATE && clk[6] > 10;
	int gw = clk[4];
	for (int i = 0; i < clk[3]; i++) {
		const uint8_t *s = clk_slots + i * 3;
		int g = dashes ? 10 : digit[s[2]];
		const uint8_t *p = clk_glyphs + g * gw * 2;
		for (int c = 0; c < gw; c++)
			mask[s[0] + c] |= (uint16_t)(p[2 * c] | p[2 * c + 1] << 8) << s[1];
	}
}

static void video_decode(void)
{
	if (vid_frame >= vid->frames)
		video_rewind();
	int i = 0;
	while (i < H * W && vid_p < vid_end) {
		uint8_t tok = *vid_p++;
		int n = (tok & 0x7f) + 1;
		if (!(tok & 0x80)) {
			i += n;
			continue;
		}
		for (int k = 0; k < n && i < H * W; k++) {
			uint8_t b = vid_p[k >> 1];
			vid_lv[i++] = (k & 1) ? (b & 15) : (b >> 4);
		}
		vid_p += (n + 1) >> 1;
	}
	vid_frame++;
}

/* a synced clip: decode on to the frame the time says (frames only follow
 * each other, so it can't jump back: when ahead, it waits) */
static uint16_t vid_next_ms;	/* synced: when the next frame is due */

static void video_sync(void)
{
	int nf = vid->frames;
	uint32_t period = clk_sync * 1000UL;
	uint32_t t = rtc_ms_of_day() % period;
	/* the nearest frame, not the one whose time has begun: the timer is
	 * aimed at frame starts, and a wake-up a hair early must not hold the
	 * frame (and then skip one) */
	int target = (int)(((uint64_t)t * nf + period / 2) / period) % nf;
	int cur = vid_frame - 1;	/* shown now; -1: nothing yet */
	int dist = cur < 0 ? target + 1 : (target - cur + nf) % nf;
	if (cur < 0 || dist <= nf / 2)	/* else ahead: hold this frame */
		while (dist-- > 0)
			video_decode();
	/* wake at the start of the frame after this one, by the clock */
	int shown = vid_frame - 1;
	uint32_t next = (uint32_t)((uint64_t)(shown + 1) * period / nf);
	int32_t wait = (int32_t)next - (int32_t)t;
	if (wait < -(int32_t)period / 2)
		wait += period;		/* t is already past the wrap */
	if (wait < 5)
		wait = 5;
	if (wait > 2 * vid->ms)
		wait = 2 * vid->ms;
	vid_next_ms = wait;
}

/* days since some day long ago, for the script's chances */
static int32_t day_number(int y, int m, int d)
{
	if (m < 3) {
		y--;
		m += 12;
	}
	return 365 * y + y / 4 - y / 100 + y / 400 + (153 * (m - 3) + 2) / 5 + d;
}

static int32_t scr_now(int32_t *day)
{
	uint16_t yr, mo, dy, hh, mm, ss;
	rtc_get_time(&yr, &mo, &dy, &hh, &mm, &ss);
	*day = day_number(yr, mo, dy);
	return rtc_ms_of_day();
}

/* KEY2 in a clock whose script has an 'on press'; not while an event of the
 * clock is on, those are never spoiled */
static void script_press(void)
{
	struct scene s;
	int32_t day, ms = scr_now(&day);
	uint32_t usb = usb_hold();
	if (vid_gen == uclip_gen && !(script_eval(scr, ms, day, -1, &s) & 1))
		scr_press = ms;
	usb_release(usb);
}

static void script_frame(void)
{
	struct scene s;
	uint8_t digit[6];
	int32_t day, ms = scr_now(&day), since = -1;
	if (scr_press >= 0)
		since = (ms - scr_press + SCR_DAY) % SCR_DAY;
	int v[3] = { ms / 3600000, ms / 60000 % 60, ms / 1000 % 60 };
	int dashes = rtc_time_quality() < RTC_Q_ESTIMATE;
	for (int i = 0; i < 6; i++)
		digit[i] = dashes ? 10 : i & 1 ? v[i / 2] % 10 : v[i / 2] / 10;
	uint32_t usb = usb_hold();
	if (vid_gen != uclip_gen) {	/* gone this very moment: the next frame sees */
		usb_release(usb);
		return;
	}
	int on = script_eval(scr, ms, day, since, &s);
	if (since >= 0 && on != 2) {	/* over, or the clock's turn */
		scr_press = -1;
		if (on)
			script_eval(scr, ms, day, -1, &s);
	}
	script_draw(scr, &s, digit, vid_lv);
	usb_release(usb);
	for (int x = 0; x < W; x++) {
		uint8_t col[H];
		for (int y = 0; y < H; y++)
			col[y] = vid_lv[y * W + x];
		vis_put_column(x, col, H);
	}
	grey_active = 1;
}

static void overlay_place(void);
static void video_frame(void)
{
	if (vid_gen != uclip_gen) {
		video_init();	/* it may have been replaced or moved */
		overlay_place();
	}
	vid_next_ms = 0;
	if (scr) {
		vid_next_ms = SCRIPT_MS;
		script_frame();
		return;
	}
	if (!vid) {
		vid_gone = !uclip_busy();	/* else it's on its way: dark until then */
	} else {
		if (clk_sync && rtc_time_quality() >= RTC_Q_ESTIMATE)
			video_sync();
		else if (vid_frame < vid->frames || !playlist_loop_end())
			video_decode();
	}
	uint16_t mask[W];
	memset(mask, 0, sizeof(mask));
	if (clk)
		clock_mask(mask);
	uint8_t col[H];
	for (int x = 0; x < W; x++) {
		for (int y = 0; y < H; y++) {
			uint8_t l = vid_lv[y * W + x];
			if ((mask[x] >> y & 1) && l == clk[1])
				l = clk[2];	/* only on the background */
			col[y] = l;
		}
		vis_put_column(x, col, H);
	}
	grey_active = 1;
}

/* every demo's state must fit after acc[] in vis_mem */
_Static_assert(H * W + NSTARS * sizeof(struct star) <= VIS_MEM_SIZE, "stars");
_Static_assert(H * W + W * sizeof(struct drop) <= VIS_MEM_SIZE, "drops");
_Static_assert(H * W + NBALLS * sizeof(struct ball) <= VIS_MEM_SIZE, "balls");
_Static_assert(H * W + 2 * H * sizeof(uint64_t) <= VIS_MEM_SIZE, "life");
_Static_assert(W <= 64, "life rows are 64-bit words");
_Static_assert(2 * H * W + W * sizeof(struct dcol) <= VIS_MEM_SIZE, "decode columns");

/* ------------------------------------------------------------- runner */

struct demo {
	void (*init)(void);
	void (*frame)(void);
	uint16_t ms;
	uint8_t own_output;	/* writes fb_grey itself (MANDEL, FIRE) */
};

/* same order as enum demo_id in demos.h */
static const struct demo demos[DEMO_COUNT] = {
	[DEMO_TXT_GLIDE]  = { glide_init,   glide_frame,    28 },
	[DEMO_TXT_WAVE]   = { wave_init,    wave_frame,     28 },
	[DEMO_TXT_SHINE]  = { shine_init,   shine_frame,    28 },
	[DEMO_TXT_GLITCH] = { glitch_init,  glitch_frame,   28 },
	[DEMO_TXT_BURN]   = { burn_init,    burn_frame,     BURN_MS },
	[DEMO_TXT_DECODE] = { decode_init,  decode_frame,   30 },
	[DEMO_TXT_TYPE]   = { type_init,    type_frame,     30 },
	[DEMO_TXT_PULSE]  = { pulse_init,   pulse_frame,    28 },
	[DEMO_TXT_FADE]   = { fade_init,    fadetext_frame, 28 },
	[DEMO_MANDEL] = { mandel_begin, mandel_frame, 40, 1 },
	[DEMO_FIRE]   = { fire_begin,  fire_frame,   45, 1 },
	[DEMO_STARS]  = { stars_init,  stars_frame,  30 },
	[DEMO_LISSA]  = { NULL,        liss_frame,   30 },
	[DEMO_LIFE]   = { life_init,   life_frame,   40 },
	[DEMO_MATRIX] = { matrix_init, matrix_frame, 40 },
	[DEMO_LAVA]   = { lava_init,   lava_frame,   40 },
	[DEMO_VIDEO]  = { video_init,  video_frame,  40, 1 },	/* ms: the clip's */
	[DEMO_PET]        = { pet_init,     pet_frame,      50, 1 },
};

static int cur;
volatile uint8_t demos_shows;	/* SHOWS_* */

static uint16_t frame_ms(void)
{
	if (cur == DEMO_VIDEO && vid_next_ms)
		return vid_next_ms;	/* a synced clip: timed by the clock */
	if (cur == DEMO_VIDEO && vid)
		return vid->ms;
	return demos[cur].ms;
}

static void render(void)
{
	uint8_t col[H];
	for (int x = 0; x < W; x++) {
		for (int y = 0; y < H; y++)
			col[y] = (acc[y][x] * 15 + 127) / 255;
		vis_put_column(x, col, H);
	}
	grey_active = 1;
}

static void overlay_tick(void);
static void demos_exit(void);
static uint16_t demos_task(tmosTaskID id, uint16_t events)
{
	if (events & EVT_FRAME) {
		if (plug_on && cur == DEMO_PET) {	/* the pet waits */
			pet_wait();
			tmos_start_task(demos_taskid, EVT_FRAME, MS_TO_TMOS(frame_ms()));
			return events ^ EVT_FRAME;
		}
		overlay_tick();
		demos[cur].frame();
		if (cur == DEMO_VIDEO && vid_gone && playlist_on) {
			playlist_clip_gone();
		} else if (cur == DEMO_VIDEO && vid_gone) {
			demos_exit();
			return events ^ EVT_FRAME;
		}
		t++;
		if (!demos[cur].own_output)
			render();
		tmos_start_task(demos_taskid, EVT_FRAME, MS_TO_TMOS(frame_ms()));
		return events ^ EVT_FRAME;
	}
	return 0;
}

void demos_stop(void)
{
	if (demos_taskid != INVALID_TASK_ID)
		tmos_stop_task(demos_taskid, EVT_FRAME);
	grey_active = 0;
	overlay_on = 0;
	demos_shows = 0;
}

static void demos_exit(void)
{
	if (cur == DEMO_PET)
		pet_save();
	return_to_list(demos_shows);	/* stops it, too */
}

/* KEY2 short in a text style: straight on to the next message (the same
 * one again if there is only one), its start right on the screen */
static void text_skip(void)
{
	struct page n;

	switch (cur) {
	case DEMO_TXT_DECODE:
	case DEMO_TXT_TYPE:
	case DEMO_TXT_PULSE:
	case DEMO_TXT_FADE:
		page_first(&n, msg_after(pg.bm));
		if (!n.bm)
			return;
		pg = n;
		if (cur == DEMO_TXT_DECODE) {
			memset(acc, 0, H * W);
			decode_page();
			dc_timer = DC_RAIN << 8;	/* skip the plain rain */
		} else if (cur == DEMO_TXT_TYPE) {
			type_page();
		} else if (cur == DEMO_TXT_PULSE) {
			pu_ph = 0;
		} else {
			page_next(&pg2, &pg);
			fa_timer = 0;
		}
		break;
	default:
		if (!text_bm)
			return;
		text_set(msg_after(text_bm));
		text_pos = 0;	/* a scrolling one starts at the left edge */
	}
}

static int is_text_style(int d)
{
	return d >= DEMO_TXT_GLIDE && d <= DEMO_TXT_FADE;
}

/* ---- overlay: KEY2 short in the demos and clips shows and hides it (and
 * the badge remembers which, see main.c). Not in the clocks.
 *
 * What it shows and where comes from the app as a blob (kept by main.c):
 *   every_s n_items, then per item
 *     x y flags w h n_segs   (x, y: int8, where the item's top-left corner
 *                            goes, off the screen allowed; flags bit 0: a
 *                            dark outline round it)
 *   then per segment
 *     type x y  and for type 0 (pixels): n_cols, n_cols x u16 LE
 *                   for type 1 ({time}): nothing, HH:MM:SS drawn here
 * Positions are within the item, bit y of a column = row y. With more than
 * one item they take turns, every_s seconds each. */
uint16_t overlay_cols[OVERLAY_MAX_W];
volatile uint8_t overlay_w, overlay_h;
volatile uint8_t overlay_on;
int8_t overlay_x, overlay_y;
uint8_t overlay_outline;
#define OV_HDR     2		/* every_s n_items */
#define OV_ITEM    6		/* x y flags w h n_segs */
#define SEG_PIXELS 0
#define SEG_TIME   1
#define TIME_W     27		/* HH:MM:SS: 6 digits x 3, 2 colons, 7 gaps */
#define TIME_H     4

/* the minifont's digits, 3 columns each (bit y = row y, 4 rows); fixed
 * width so the clock doesn't shift as it ticks */
static const uint8_t time_digits[10][3] = {
	{ 0x0f, 0x09, 0x0f }, { 0x01, 0x0f, 0x00 }, { 0x0d, 0x0d, 0x0b },
	{ 0x09, 0x0b, 0x0f }, { 0x07, 0x04, 0x0f }, { 0x0b, 0x0b, 0x0d },
	{ 0x0f, 0x0d, 0x0d }, { 0x01, 0x05, 0x0f }, { 0x0f, 0x0b, 0x0f },
	{ 0x0b, 0x0b, 0x0f },
};

/* Walk a blob; returns 1 if every item and segment is inside its bounds */
int overlay_blob_check(const uint8_t *b, int len)
{
	if (len < OV_HDR || b[0] == 0 || b[1] == 0 || b[1] > 8)
		return 0;
	int i = OV_HDR;
	for (int it = 0; it < b[1]; it++) {
		if (i + OV_ITEM > len)
			return 0;
		int8_t ix = b[i], iy = b[i + 1];
		if (ix < -OVERLAY_MAX_W || ix > W || iy < -H || iy > H || (b[i + 2] & ~1))
			return 0;
		int w = b[i + 3], h = b[i + 4], n = b[i + 5];
		i += OV_ITEM;
		if (w == 0 || w > OVERLAY_MAX_W || h == 0 || h > H)
			return 0;
		for (int sg = 0; sg < n; sg++) {
			if (i + 3 > len)
				return 0;
			int type = b[i], x = b[i + 1], y = b[i + 2];
			i += 3;
			if (type == SEG_PIXELS) {
				if (i + 1 > len)
					return 0;
				int nc = b[i++];
				if (x + nc > w || i + 2 * nc > len)
					return 0;
				for (int c = 0; c < nc; c++)
					if ((uint32_t)(b[i + 2 * c] | b[i + 2 * c + 1] << 8) << y >> h)
						return 0;	/* a pixel below the item */
				i += 2 * nc;
			} else if (type == SEG_TIME) {
				if (x + TIME_W > w || y + TIME_H > h)
					return 0;
			} else {
				return 0;
			}
		}
	}
	return i == len;
}

static int8_t ov_item = -1, ov_sec = -1;	/* what overlay_cols holds now */

/* the bottom button starts something in this clock */
static int key2_taken(void)
{
	return cur == DEMO_VIDEO && scr && scr_button;
}

/* a clock is there to be read: nothing goes on top of it, on its own or in the
 * playlist. Asked anew each time, as what's in this place can be replaced */
static int is_clock(void)
{
	const struct uclip_hdr *c = cur == DEMO_VIDEO ? uclip_by_id(vid_id) : NULL;
	return c && uclip_kind(c) == CLIP_KIND_CLOCK;
}

static void overlay_place(void)
{
	/* not over the text styles: KEY2 goes to the next message there, so
	 * nothing could hide it */
	overlay_on = overlay_shown && overlay_blob_len && overlay_w
		     && !is_text_style(cur) && cur != DEMO_PET && !key2_taken() && !is_clock();
}

static void draw_time(int x, int y, int hh, int mm, int ss)
{
	int v[6] = { hh / 10, hh % 10, mm / 10, mm % 10, ss / 10, ss % 10 };
	int dashes = rtc_time_quality() < RTC_Q_ESTIMATE;	/* see rtc.h */
	for (int d = 0; d < 6; d++) {
		for (int c = 0; c < 3; c++)
			overlay_cols[x + c] |= (dashes ? 0x04 : time_digits[v[d]][c]) << y;
		x += 4;
		if (d == 1 || d == 3) {		/* colon: rows 1 and 3 */
			overlay_cols[x] |= 0x0a << y;
			x += 2;
		}
	}
}

/* Build item `item` into overlay_cols for the given time */
static void overlay_compose(int item, int hh, int mm, int ss)
{
	const uint8_t *b = overlay_blob;
	int i = OV_HDR;
	for (int it = 0; it < item; it++) {	/* skip to it */
		int n = b[i + 5];
		i += OV_ITEM;
		for (int sg = 0; sg < n; sg++) {
			int type = b[i];
			i += 3;
			if (type == SEG_PIXELS)
				i += 1 + 2 * b[i];
		}
	}
	int8_t ix = b[i], iy = b[i + 1];
	int fl = b[i + 2], w = b[i + 3], h = b[i + 4], n = b[i + 5];
	i += OV_ITEM;
	overlay_w = 0;		/* hidden while it's built */
	overlay_x = ix;
	overlay_y = iy;
	overlay_outline = fl & 1;
	memset(overlay_cols, 0, sizeof(overlay_cols));
	for (int sg = 0; sg < n; sg++) {
		int type = b[i], x = b[i + 1], y = b[i + 2];
		i += 3;
		if (type == SEG_PIXELS) {
			int nc = b[i++];
			for (int c = 0; c < nc; c++, i += 2)
				overlay_cols[x + c] |= (b[i] | b[i + 1] << 8) << y;
		} else {
			draw_time(x, y, hh, mm, ss);
		}
	}
	overlay_h = h;
	overlay_w = w;
	overlay_place();
}

/* Once per frame while it shows: switch items and tick the clock */
static void overlay_tick(void)
{
	int len = overlay_blob_len;
	if (!overlay_shown || len == 0)
		return;
	uint16_t yr, mo, dy, hh, mm, ss;
	rtc_get_time(&yr, &mo, &dy, &hh, &mm, &ss);	/* by the crystal */
	uint32_t now = hh * 3600u + mm * 60u + ss;
	int item = (now / overlay_blob[0]) % overlay_blob[1];
	if (item != ov_item || ss != ov_sec) {
		ov_item = item;
		ov_sec = ss;
		overlay_compose(item, hh, mm, ss);
	}
}

/* main.c: new content arrived (or was removed) */
void overlay_changed(void)
{
	ov_item = ov_sec = -1;		/* redraw at the next frame */
	if (!overlay_blob_len) {
		overlay_w = 0;
		overlay_place();
	}
}

static void overlay_toggle(void)
{
	if (key2_taken()) {
		script_press();
		return;
	}
	if (!overlay_blob_len || is_clock())
		return;		/* nothing stored, or not to be seen here */
	overlay_shown = !overlay_shown;
	overlay_shown_save();
	overlay_place();
	ov_item = ov_sec = -1;
	overlay_tick();
}

void demos_init(void)
{
	demos_taskid = TMOS_ProcessEventRegister(demos_task);
}

void demos_start_clip(int id)
{
	if (!uclip_by_id(id))
		return;
	vid_id = id;
	demos_start(DEMO_VIDEO);
}

int demos_clip_loops(void)
{
	return cur == DEMO_VIDEO && vid && !scr && !clk && !clk_sync && vid->frames > 1;
}

/* what demos_stop() stopped, from its start; after a stream (main.c) */
void demos_resume(void)
{
	if (cur == DEMO_VIDEO && !uclip_by_id(vid_id) && playlist_on)
		playlist_skip();	/* removed meanwhile */
	else if (cur == DEMO_VIDEO && !uclip_by_id(vid_id))
		return_to_menu();
	else
		demos_start(cur);
}

void demos_start(int which)
{
	if (which < 0 || which >= DEMO_COUNT)
		return;
	cur = which;
	t = 0;
	/* boot back into this next time */
	if (cur == DEMO_VIDEO)
		remember_mode(MODE_KIND_CLIP, vid_id);
	else
		remember_mode(MODE_KIND_DEMO, cur);
	demos_shows = cur == DEMO_PET ? SHOWS_GAME : cur != DEMO_VIDEO ? is_text_style(cur) ? SHOWS_TEXT : SHOWS_DEMO
		: uclip_kind(uclip_by_id(vid_id)) == CLIP_KIND_CLOCK ? SHOWS_CLOCK : SHOWS_CLIP;

	uint16_t yr, mo, dy, hr, mn, sc;
	RTC_GetTime(&yr, &mo, &dy, &hr, &mn, &sc);
	rng ^= (uint32_t)(dy * 86400 + hr * 3600 + mn * 60 + sc) * 2654435761u;
	if (!rng)
		rng = 1;

	memset(vis_mem, 0, sizeof(vis_mem));
	if (demos[cur].init)
		demos[cur].init();

	/* KEY1 (top): short exits, held cycles the brightness like in the
	 * normal text animation. KEY2 (by the USB port): short goes to the next
	 * message in the text styles, to the next one in the playlist, and shows or hides the overlay in the
	 * other demos and clips (nothing in a clock without an 'on press'), held switches the badge off. */
	overlay_w = 0;
	ov_item = ov_sec = -1;
	scr_press = -1;
	overlay_place();
	btn_onOnePress(KEY1, demos_exit);
	btn_onOnePress(KEY2, is_text_style(cur) ? text_skip
		: playlist_on ? playlist_skip : overlay_toggle);
	btn_onLongPress(KEY1, cycle_brightness);
	btn_onLongPress(KEY2, combo_off);
	if (cur == DEMO_PET) {	/* both short presses are its own */
		btn_onOnePress(KEY1, pet_pick);
		btn_onOnePress(KEY2, pet_do);
		btn_onLongPress(KEY1, demos_exit);
	}
#if HW_KEY_COUNT == 4
	auxbtn_onOnePress(KEY3, demos_exit);
	auxbtn_onOnePress(KEY4, demos_exit);
#endif

	demos[cur].frame();
	if (!demos[cur].own_output)
		render();
	tmos_start_task(demos_taskid, EVT_FRAME, MS_TO_TMOS(frame_ms()));
}
