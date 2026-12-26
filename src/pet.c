/* Pet Blob: it hatches, eats, plays, sleeps, makes a mess, and dies if it's
 * neglected (or fed too much).
 *
 * Its life goes on by the clock, a minute at a time (live()). What it missed
 * while something else was on, or the badge was off, is made up for when it's
 * next on show, so nothing runs in the background. A clock that isn't trusted
 * (rtc.h) doesn't count: then only the minutes it's looked at do.
 *
 * It's drawn from ellipses with smooth edges, into 44 x 11 levels in vis_mem.
 * Positions are in 1/16 px (P(1) = one pixel), levels in 1/16 of the LEDs' 0-15. */
#include "pet.h"
#include "ngctrl.h"
#include "demos.h"
#include "data.h"
#include "fontmini.h"
#include "leddrv.h"
#include "rtc.h"
#include "ISP583.h"
#include <stdlib.h>
#include <string.h>

#define W	LED_COLS
#define H	LED_ROWS
#define P(x)	((int)((x) * 16))
#define L(x)	((int)((x) * 16))

/* ---------------------------------------------------------------- its life */

#define PET_EEPROM	0x7F80	/* the last page, between the playlist and the highscore */
#define MAGIC		0x47

enum { EGG, BABY, CHILD, ADULT, DEAD };
enum { BURST, STARVED, EATEN };

static struct pet_state {
	uint8_t magic, stage;
	uint8_t seen;		/* the stage last shown: a new one is an event */
	uint8_t cause;		/* of death */
	uint8_t food;		/* 0-100; more is overfed, 200 is the end */
	uint8_t fun, energy;	/* 0-100 */
	uint8_t dirt;		/* droppings, 0-4 */
	uint16_t starving, flies;	/* minutes without food, in the filth */
	uint16_t gut;		/* awake minutes since the last dropping */
	uint16_t extra;		/* minutes lived without a clock since `last` */
	uint8_t good, bad;	/* hours, up to when it's grown up */
	uint8_t wild;		/* what it grew into */
	uint8_t bed;		/* put to bed, or fell over */
	uint8_t up;		/* minutes it stays up at night, once woken */
	uint8_t finds;		/* the treasures it has, one bit each */
	uint8_t pad, check;
	uint32_t age;		/* minutes */
	uint32_t last;		/* the minute it has lived to; 0 = no clock yet */
} pet __attribute__((aligned(4)));
_Static_assert(PET_EEPROM + sizeof(pet) <= HIGHSCORE_EEPROM_OFFSET, "last page");

#define HATCH_MIN	3
#define CHILD_MIN	(1 * 1440)
#define ADULT_MIN	(5 * 1440)
#define STARVE_MIN	(48 * 60)	/* without food, after 20 h or so of getting hungry */
#define FLIES_MIN	(36 * 60)	/* with 4 droppings about */
#define GUT_MIN		(8 * 60)
#define FULL		100
#define BURSTS		200
#define MEAL		25
#define NTREASURES	6

static uint8_t loaded, started, dirty;
static struct pet_state in;	/* a pet from a backup, */
static volatile uint8_t in_wait;	/* waiting for the task to take it, */
static uint8_t fresh;		/* and just taken */
static uint32_t up_ms;		/* uptime, up to where the minutes are counted */
static uint32_t rng = 1;

static uint32_t rnd(uint32_t n)
{
	rng ^= rng << 13;
	rng ^= rng >> 17;
	rng ^= rng << 5;
	return rng % n;
}

static uint8_t pet_check(const struct pet_state *p)
{
	const uint8_t *b = (const uint8_t *)p;
	uint8_t c = 0x96;
	for (unsigned i = 0; i < sizeof(pet); i++)
		if (b + i != &p->check)
			c = (uint8_t)((c << 1 | c >> 7) ^ b[i]);
	return c;
}

static int pet_valid(const struct pet_state *p)
{
	return p->magic == MAGIC && p->check == pet_check(p) && p->stage <= DEAD
		&& p->cause <= EATEN;
}

/* at boot; without one there's an egg the first time it's on show */
void pet_load(void)
{
	loaded = 1;
	EEPROM_READ(PET_EEPROM, &pet, sizeof(pet));
	if (!pet_valid(&pet))
		memset(&pet, 0, sizeof(pet));
}

void pet_save(void)
{
	if (!dirty)
		return;
	dirty = 0;
	pet.check = pet_check(&pet);
	data_last_page_write(PET_EEPROM, &pet, sizeof(pet));
}

/* minutes since year 0, or 0 when the clock isn't to be trusted */
static uint32_t clock_min(void)
{
	uint16_t y, m, d, hh, mm, ss;
	if (rtc_time_quality() < RTC_Q_ESTIMATE)
		return 0;
	rtc_get_time(&y, &m, &d, &hh, &mm, &ss);
	if (m < 3) {
		y--;
		m += 12;
	}
	return (365u * y + y / 4 - y / 100 + y / 400 + (153 * m - 457) / 5 + d) * 1440
		+ hh * 60 + mm;
}

static void new_egg(void)
{
	memset(&pet, 0, sizeof(pet));
	pet.magic = MAGIC;
	pet.food = 60;
	pet.fun = pet.energy = 80;
	pet.last = clock_min();
	dirty = 1;
}

static void die(int cause)
{
	pet.stage = DEAD;
	pet.cause = cause;
	dirty = 1;
}

static int least(void)
{
	int m = pet.food > FULL ? FULL : pet.food;
	if (pet.fun < m)
		m = pet.fun;
	if (pet.energy < m)
		m = pet.energy;
	if (FULL - 25 * pet.dirt < m)
		m = FULL - 25 * pet.dirt;
	return m;
}

static int night(int at)	/* minute of the day, -1 = who knows */
{
	return at >= 22 * 60 || (at >= 0 && at < 7 * 60);
}

static int asleep;	/* right now, for the picture and the keys */

/* one minute, at minute `at` of the day */
static void live(int at)
{
	if (pet.stage == DEAD)
		return;
	if (pet.stage == EGG) {		/* it waits for someone to see it hatch */
		if (pet.age < HATCH_MIN)
			pet.age++;
		return;
	}
	pet.age++;
	int even = pet.age;
	if (pet.up)
		pet.up--;
	int asleep = pet.bed || (night(at) && !pet.up);

	if (pet.food > FULL ? even % 3 == 0 : pet.food && even % (asleep ? 24 : 12) == 0)
		pet.food--;
	if (asleep) {
		if (even % 5 == 0 && pet.energy < 100)
			pet.energy++;
		if (pet.energy == 100)
			pet.bed = 0;
	} else {
		if (even % 10 == 0) {
			pet.fun -= pet.fun > 0;
			pet.energy -= pet.energy > 0;
			if (!pet.energy)
				pet.bed = 1;
		}
		if (++pet.gut >= GUT_MIN) {
			pet.gut = 0;
			pet.dirt += pet.dirt < 4;
		}
	}
	pet.starving = pet.food ? 0 : pet.starving + 1;
	pet.flies = pet.dirt < 4 ? 0 : pet.flies + 1;
	if (pet.starving >= STARVE_MIN)
		die(STARVED);
	else if (pet.flies >= FLIES_MIN)
		die(EATEN);
	if (pet.stage < ADULT && even % 60 == 0) {
		if (least() >= 35)
			pet.good++;
		else
			pet.bad++;
	}
	if (pet.stage == BABY && pet.age >= CHILD_MIN)
		pet.stage = CHILD;
	if (pet.stage == CHILD && pet.age >= ADULT_MIN) {
		pet.stage = ADULT;
		pet.wild = pet.bad > pet.good;
	}
}

/* up to now */
static void catch_up(uint32_t now)
{
	uint32_t up = uptime_ms();
	if (!now) {
		for (; up - up_ms >= 60000; up_ms += 60000) {
			live(-1);
			pet.extra += pet.last != 0;
		}
		return;
	}
	up_ms = up;
	if (now == pet.last)
		return;
	/* put back, or two months ahead: the clock was wrong, before or now */
	if (pet.last && now > pet.last && now - pet.last < 60 * 1440)
		for (uint32_t m = pet.last + pet.extra + 1; m <= now && pet.stage != DEAD; m++)
			live(m % 1440);
	pet.last = now;
	pet.extra = 0;
}

/* ----------------------------------------------------------------- drawing */

/* what's on now; all of it in vis_mem, which is cleared at the start */
enum { HOME, HATCH, GROW, EAT, CLEAN, DIG, FOUND, DIE, GRAVE };
static struct show {
	uint8_t cv[H][W];	/* the levels */
	uint8_t scene;
	uint8_t menu, sel;	/* the menu shows; the line */
	uint8_t stats;		/* the bars show */
	uint8_t taps;		/* on the egg */
	int8_t x, to;		/* where it is, and walks to, px */
	int8_t lx, ly;		/* where it looks */
	uint8_t treasure, dug, at, digs, digging, prize;	/* digging */
	uint32_t t0;		/* the scene began */
	uint32_t key;		/* the last press */
	uint32_t walk, look;	/* the next time it does */
} *const s = (struct show *)vis_mem;
_Static_assert(sizeof(struct show) <= VIS_MEM_SIZE, "pet");

static int lim(int v, int a, int b) { return v < a ? a : v > b ? b : v; }

/* 0..256 for t from a to b; soft at both ends */
static int ramp(int t, int a, int b)
{
	return t <= a ? 0 : t >= b ? 256 : (t - a) * 256 / (b - a);
}

static int ease(int t, int a, int b)
{
	int v = ramp(t, a, b);
	return (v * v >> 8) * (768 - 2 * v) >> 8;
}

/* -127..127, a turn in ms */
static int wave(uint32_t t, int turn) { return vis_sin(t % turn * 256 / turn); }

static void px(int x, int y, int v, int a)
{
	if (x >= 0 && x < W && y >= 0 && y < H)
		s->cv[y][x] += (v - s->cv[y][x]) * a >> 8;
}

/* an ellipse of level v, alpha a of 256 */
static void disc(int cx, int cy, int rx, int ry, int v, int a)
{
	if (rx < 1 || ry < 1)
		return;
	uint32_t r2 = (uint32_t)(rx * rx) * (ry * ry);
	int y1 = lim((cy + ry) >> 4, -1, H - 1), x1 = lim((cx + rx) >> 4, -1, W - 1);
	for (int y = lim((cy - ry) >> 4, 0, H); y <= y1; y++)
		for (int x = lim((cx - rx) >> 4, 0, W); x <= x1; x++) {
			int n = 0;
			for (int i = 0; i < 16; i++) {
				int dx = x * 16 + 2 + (i & 3) * 4 - cx;
				int dy = y * 16 + 2 + (i >> 2) * 4 - cy;
				n += abs(dx) <= rx && abs(dy) <= ry
				  && (uint32_t)(dx * dx) * (ry * ry)
				     + (uint32_t)(dy * dy) * (rx * rx) <= r2;
			}
			if (n)
				px(x, y, v, a * n >> 4);
		}
}

static void line(int x0, int y0, int x1, int y1, int r, int v)
{
	int n = (abs(x1 - x0) + abs(y1 - y0)) / 8 + 1;
	for (int i = 0; i <= n; i++)
		disc(x0 + (x1 - x0) * i / n, y0 + (y1 - y0) * i / n, r, r, v, 256);
}

/* the rows as bits, the leftmost column highest */
static void bits(int x, int y, const uint16_t *b, int n, int w, int v)
{
	for (int j = 0; j < n; j++)
		for (int i = 0; i < w; i++)
			if (b[j] >> (w - 1 - i) & 1)
				px(x + i, y + j, v, 256);
}

/* like fb_puts_small() in main.c; returns the x after it. most: letters */
static int text(int x, int y, const char *t, int v, int most)
{
	for (; *t && most-- > 0; t++) {
		const uint8_t *g = font_mini[*t - ' '];
		if (*t == ' ') {
			x += 2;
			continue;
		}
		for (int i = 0; i < 3; i++) {
			if (!g[i])
				continue;
			for (int j = 0; j < 5; j++)
				if (g[i] >> j & 1)
					px(x, y + j, v, 256);
			x++;
		}
		x++;
	}
	return x;
}

/* n with "day" or "days"; 12 characters */
static char *days(char *b)
{
	int n = pet.age / 1440;
	char *p = b;
	for (int d = 1000, on = 0; d; d /= 10)
		if (on |= n >= d || d == 1)
			*p++ = '0' + n / d % 10;
	strcpy(p, n == 1 ? " Day" : " Days");
	return b;
}

static void dim(int f)		/* everything, of 256 */
{
	uint8_t *c = (uint8_t *)s->cv;
	for (int i = 0; i < W * H; i++)
		c[i] = c[i] * f >> 8;
}

/* half the width at each 1/32 of the height: a superellipse, of 256 */
static const uint8_t dome[33] = {
	255, 255, 255, 255, 255, 255, 254, 254, 253, 252, 250, 249, 247, 245, 243,
	240, 237, 233, 230, 226, 221, 216, 210, 203, 196, 188, 178, 167, 155, 139,
	120, 91, 0
};

static const struct { uint8_t w, h, eye, ant; } ages[] = {
	[BABY]  = { P(7),  P(5.4), P(1.55), P(1.4) },
	[CHILD] = { P(9),  P(7.2), P(1.9),  P(1.7) },
	[ADULT] = { P(11), P(9),   P(2.25), P(1.6) },
};

struct look {
	int cx, base;		/* px: the middle column, the row under it */
	int8_t lx, ly;		/* the eye: -1..1 */
	uint8_t age, wild;
	int lid, mouth;		/* 0..16 */
	int mood, glow, droop;	/* 0..16 */
	int wide;		/* overfed: 1/16 px */
	int grow, sq;		/* size of 256; squeezed, of 256 */
	uint8_t smile, noeye, noant, small;	/* small: the pupil */
	int (*gone)(int x, int y);	/* pixels that are missing */
};

static struct look normal(void)
{
	int m = least();
	struct look p = { .cx = s->x, .base = H, .age = lim(pet.stage, BABY, ADULT),
		.wild = pet.wild, .grow = 256, .lx = s->lx, .ly = s->ly,
		.mood = lim(m / 4, 3, 16), .glow = lim(m / 5, 2, 16),
		.droop = lim(16 - m * 16 / 40, 0, 13), .smile = m > 45,
		.wide = pet.food > FULL ? (pet.food - FULL) * 2 : 0,
		.lid = m < 25 ? 7 : pet.wild ? 4 : 0 };
	return p;
}

static void draw_pet(const struct look *p)
{
	int w = ages[p->age].w + p->wide, h = ages[p->age].h, r = ages[p->age].eye;
	w = w * p->grow >> 8;
	w += w * p->sq * 5 >> 11;
	h = (h * p->grow >> 8) * (256 - p->sq) >> 8;
	r = r * p->grow >> 8;
	if (w < 16 || h < 16)
		return;
	int cx = p->cx * 16 + 8, base = p->base * 16;
	int lo = 32 + 2 * p->mood, hi = 64 + p->mood * 88 / 16;
	#define SKIN(x, y) (lo + ((hi - lo) * lim((base - (y)) * 192 / h \
				+ (8 * w - 16 * ((x) - cx)) * 90 / (16 * w), 0, 256) >> 8))

	if (!p->noant) {	/* the lamp on its head: how it feels */
		int tx = cx + (P(1.2) + P(2.2) * p->droop / 16) * w / P(11);
		int ty = base - h - ages[p->age].ant * (32 - 3 * p->droop) / 32;
		line(cx, base - h + 13, tx, ty, 7, lo + 16);
		disc(tx + 5, ty, 35, 35, L(15), (p->age == BABY ? 2 : 3) * p->glow);
		px((tx + 5) >> 4, ty >> 4, 64 + 11 * p->glow, 256);
	}
	for (int y = lim((base - h) >> 4, 0, H); y < H && y * 16 < base; y++)
		for (int x = lim((cx - w / 2) >> 4, 0, W); x <= (cx + w / 2) >> 4 && x < W; x++) {
			int n = 0;
			if (p->gone && p->gone(x, y))
				continue;
			for (int i = 0; i < 16; i++) {
				int dx = x * 16 + 2 + (i & 3) * 4 - cx;
				int v = (base - (y * 16 + 2 + (i >> 2) * 4)) * 32 / h;
				n += v >= 0 && v <= 32 && abs(dx) * 512 <= w * dome[v];
			}
			if (n)
				px(x, y, SKIN(x * 16 + 8, y * 16 + 8), n * 16);
		}
	if (p->wild)		/* spikes */
		for (int i = -2; i <= 2; i++)
			px(p->cx + 2 * i, ((base - h) >> 4) + (abs(i) == 2) - (i == 0), hi, 200);

	/* the eye sits on whole pixels, or it's a blur */
	int ey = (base - h * (p->age == BABY ? 128 : 174) / 256) >> 4, k = r >> 4;
	if (!p->noeye && p->lid < 16) {
		int far = r > 48 ? 2 : 1;
		disc(cx, ey * 16 + 8, r, r, L(15), 256);
		int qx = p->cx + p->lx * far, qy = ey + p->ly;
		if (r > 25 && !p->small)
			disc(qx * 16 + 8, qy * 16 + 8, r / 2 + 1, r / 2 + 1, 0, 256);
		px(qx, qy, 0, 256);
		for (int y = ey - k; y < ey - k + (2 * k + 1) * p->lid / 16; y++)
			for (int x = p->cx - k; x <= p->cx + k; x++)
				px(x, y, SKIN(x * 16 + 8, y * 16 + 8) + 8, 256);
	} else if (!p->noeye) {
		for (int x = p->cx - k; x <= p->cx + k; x++)
			px(x, ey, 0, 220);
	}
	int my = base - h * 44 / 256, mw = w * 61 / 256;
	if (p->mouth > 0) {
		disc(cx, my - 5 * p->mouth / 16, mw, 8 + 18 * p->mouth / 16, 0, 256);
		if (p->age == ADULT)
			for (int i = -2; i <= 2; i += p->wild ? 1 : 4)
				if (i)
					px(p->cx + i, (my - 5 - 10 * p->mouth / 16) >> 4, L(14), 256);
	} else if (p->age != BABY) {
		int m = mw * 13 / 256;
		for (int x = p->cx - m; x <= p->cx + m; x++)
			px(x, my >> 4, p->wild && x & 1 ? L(13) : 0, 205);
		if (p->smile) {
			px(p->cx - m - 1, (my >> 4) - 1, 0, 200);
			px(p->cx + m + 1, (my >> 4) - 1, 0, 200);
		}
	}
	#undef SKIN
}

/* an eye on its own; ang: where it looks, 256 a turn */
static void eyeball(int x, int y, int r, int ang, int small)
{
	int qx = x + vis_sin(ang + 64) * r * 2 / 640, qy = y + vis_sin(ang) * r * 2 / 640;
	disc(x, y, r, r, L(15), 256);
	if (!small)
		disc(qx, qy, r / 2, r / 2, 0, 256);
	px(qx >> 4, qy >> 4, 0, 256);
}

static const uint16_t skull_bone[8] = { 0x7C, 0xFE, 0x183, 0x183, 0x82, 0xEE, 0x54, 0x54 };
static const uint16_t skull_hole[8] = { 0, 0, 0x7C, 0x7C, 0x7C, 0x10, 0, 0 };
static void skull(int x, int v)
{
	bits(x, 3, skull_hole, 8, 9, 0);
	bits(x, 3, skull_bone, 8, 9, v);
}

static void meat(int x, int y, int left)	/* left: of 256 */
{
	disc(x, y, P(1.9) * left >> 8, P(1.9) * left >> 8, L(11), 256);
	line(x + 24, y + 19, x + 50, y + 40, 7, L(14));
}

static void dropping(int x, uint32_t t)
{
	disc(x * 16, P(10.3), P(2), P(.9), L(5), 256);
	disc(x * 16, P(9.1), P(1.2), P(.9), L(6), 256);
	px(x, 7, L(7), 256);
	for (int k = -1; k <= 1; k += 2)
		px(x + k + wave(t + k * 200, 1260) / 90, 6 - (t / 220 + k) % 3, L(3), 256);
}

static const char *const lines[] = { "Feed", "Play", "Clean", "Sleep" };
enum { FEED, PLAY, MOP, REST, NLINES };

static void mop(int x, int y)		/* px */
{
	line(x * 16 + 88, y * 16 + 4, x * 16 + 48, y * 16 + 60, 7, L(9));
	for (int i = 0; i < 5; i++) {
		px(x + i, y + 4, L(13), 256);
		if (!(i & 1))
			px(x + i, y + 5, L(13), 256);
	}
}

/* what it digs up, 7 x 7 */
static const struct { char name[6]; uint8_t b[7]; } things[] = {
	{ "Gem",   { 0x1C, 0x3E, 0x7F, 0x7F, 0x3E, 0x1C, 0x08 } },
	{ "Bone",  { 0x03, 0x07, 0x0E, 0x1C, 0x38, 0x70, 0x60 } },
	{ "Key",   { 0x00, 0x30, 0x48, 0x4F, 0x4B, 0x30, 0x00 } },
	{ "Ring",  { 0x08, 0x1C, 0x22, 0x41, 0x41, 0x22, 0x1C } },
	{ "Crown", { 0x00, 0x49, 0x6B, 0x7F, 0x7F, 0x7F, 0x00 } },
	{ "Star",  { 0x08, 0x1C, 0x7F, 0x3E, 0x3E, 0x77, 0x41 } },
	{ "Boot",  { 0x38, 0x38, 0x38, 0x3C, 0x3F, 0x3F, 0x00 } },
	{ "Snack", { 0 } },
};
enum { BOOT = NTREASURES, SNACK };

/* ------------------------------------------------------------- the scenes */

static void go(int scene)
{
	s->scene = scene;
	s->t0 = uptime_ms();
	s->menu = s->stats = 0;
	s->key = s->t0;
}

/* seconds of blinking are rare: 0..16 */
static int blink(uint32_t t)
{
	int k = t % 2900;
	return k < 220 ? 16 - abs(k - 110) * 16 / 110 : 0;
}

static void egg(int t)
{
	int crack = lim(s->taps + pet.age * 8 / HATCH_MIN, 0, 8);
	int k = t % 1100, wob = k < 500 ? wave(t, 440) * (250 - abs(k - 250)) / 250 * (4 + crack) / 12 : 0;
	int cx = P(22);
	for (int y = 1; y < H; y++) {	/* it leans from its foot */
		int dy = y * 16 + 8 - P(6.2), hw = 0;
		while (hw * hw * 77 * 77 + dy * dy * 59 * 59 < 59 * 59 * 77 * 77)
			hw++;
		if (dy < 0)		/* narrower at the top */
			hw = hw * (180 + dy / 5) / 180;
		int c = cx + wob * (11 - y) * 3 / 128;
		for (int x = 16; x < 28; x++) {
			int cov = lim(lim(x * 16 + 16, 0, c + hw) - lim(x * 16, c - hw, W * 16), 0, 16);
			px(x, y, L(5) + L(6) * lim(256 - y * 22 + (cx - x * 16) * 2, 0, 256) / 256, cov * 16);
		}
	}
	for (int i = 0; i < crack; i++)
		px(18 + i + wob / 80, 6 - (i & 1), wave(t, 565) > 0 && crack > 4 ? L(15) : 0, 256);
	if (pet.age >= HATCH_MIN || s->taps >= 8)
		go(HATCH);
}

static void hatch(int t)
{
	for (int i = 0; i < 12; i++) {	/* the shell */
		int a = 3 + i * 11, v = 12 + 6 * (i * 7 % 5) / 5;
		int x = P(22) + vis_sin(a + 64) * v * t / 5300, y = P(6) - vis_sin(a) * v * t / 7900 + t * (t / 16) / 65;
		disc(x, y > P(10.5) ? P(10.5) : y, 11, 11, y > P(10.5) ? L(4) : L(9), 256);
	}
	if (t < 350)
		disc(P(22), P(6), P(4) + t / 4, P(4) + t / 4, L(15), 256 - t * 256 / 350);
	struct look p = normal();
	p.cx = 22;
	p.age = BABY;
	p.grow = ease(t, 150, 450);
	p.lid = 16 - ramp(t, 300, 600) / 16;
	p.ly = 0;
	p.lx = t > 900 ? wave(t, 1900) / 70 : 0;
	if (t > 700 && t < 1700) {
		p.base -= abs(wave(t, 1000)) / 50;
		p.mouth = 10;
	}
	draw_pet(&p);
	if (t > 2600) {
		pet.stage = pet.seen = BABY;
		pet.age = 0;
		pet.last = clock_min();
		dirty = 1;
		s->x = 22;
		go(HOME);
	}
}

static void grow(int t)		/* the old and the new in turn */
{
	struct look p = normal();
	p.cx = 22;
	p.lx = p.ly = p.lid = 0;
	if (t < 1800 && (t / (t < 900 ? 300 : 150) & 1) == 0) {
		p.age--;
		p.wild = 0;
	}
	if (t > 1800) {
		p.mouth = 12;
		p.base -= t / 200 & 1;
	}
	draw_pet(&p);
	for (int i = 0; i < 6 && t > 1800; i++) {
		int d = (t - 1800) / 6;
		px((P(22) + vis_sin(i * 43 + 74) * d / 80) >> 4, (P(5) - vis_sin(i * 43 + 10) * d / 127) >> 4, L(12), 256);
	}
	if (t > 3000) {
		pet.seen = pet.stage;
		dirty = 1;
		s->x = 22;
		go(HOME);
	}
}

static void bar(int y, int v, int max)	/* 24 px: the last one in grey */
{
	int n = lim(v, 0, max) * 24 * 16 / max;
	for (int x = 0; x < 24; x++, n -= 16)
		for (int j = 0; j < 2; j++)
			px(19 + x, y + j, L(1) + lim(n, 0, 16) * L(12) / 16, 256);
}

static void home(int t)
{
	uint32_t now = uptime_ms();
	int slim = s->menu || s->stats;
	if (slim && now - s->key > 6000)
		slim = s->menu = s->stats = 0;

	int right = 37;		/* it keeps clear of its droppings */
	if (!slim)
		for (int i = 0; i < pet.dirt; i++) {
			dropping(41 - 5 * i, now + 300 * i);
			right -= i ? 5 : 3;
		}
	struct look p = normal();
	int left = (ages[pet.stage].w + p.wide) / 32 + 1;
	if (right > W - left)
		right = W - left;
	if (slim) {		/* on the left, next to the menu */
		p.wide = lim(p.wide, 0, 32);
		p.lx = 1;
		p.ly = 0;
		left = lim(left, 0, 8);
		s->to = s->x = left;
		p.cx = left;
	} else if (s->x < left && !asleep) {
		p.cx = s->x = s->to = left;
	} else if (!asleep && now >= s->walk) {
		if (s->x == s->to) {
			if (rnd(4) == 0 && pet.energy > 10)
				s->to = left + rnd(lim(right - left, 1, W));
			s->walk = now + 700;
		} else {
			s->x += s->to > s->x ? 1 : -1;
			s->walk = now + 110;
		}
	}
	if (!slim && s->x != s->to) {
		p.lx = s->to > s->x ? 1 : -1;
		p.ly = 0;
		p.base -= (s->x & 1) && pet.food <= 130;	/* hops, if it can */
	} else if (now >= s->look) {
		s->lx = rnd(3) - 1;
		s->ly = rnd(4) == 0;
		s->look = now + 900 + rnd(2500);
	}
	int b = blink(now);
	if (b > p.lid)
		p.lid = b;
	p.sq = 10 + wave(now, 1500) / 16;
	p.glow = lim(p.glow + wave(now, 1700) / 50, 0, 16);
	if (asleep) {
		static const uint8_t star[] = { 3, 1, 8, 4, 14, 1, 33, 2, 38, 6, 41, 1, 29, 5 };
		if (!slim)
			for (int i = 0; i < 14; i += 2)
				px(star[i], star[i + 1], 40 + wave(now + i * 370, 2100 + i * 90) / 4, 256);
		p.lid = 16;
		p.mood = 5;
		p.glow = 3 + wave(now, 3000) / 60;
		p.sq = 20 + wave(now, 3000) / 9;
	}
	draw_pet(&p);
	if (asleep && !slim)
		for (int i = 0; i < 3; i++) {	/* z */
			static const uint16_t z[] = { 7, 2, 7 };
			int k = (now + i * 1000) % 3000;
			bits(s->x + 5 + k / 330, 5 - k / 430, z, 3, 3, vis_sin(k * 128 / 3000) * L(9) / 127);
		}
	if (!asleep && pet.food < 15 && !slim) {	/* a drop of sweat */
		int k = now % 1250;
		px(s->x + 4, 4 + k / 200, L(14), 256 - k / 5);
	}

	if (s->menu) {
		int x = 15 + (lim(200 - (int)(now - s->key), 0, 200) / 20);
		switch (s->sel) {
		case FEED:
			meat(x * 16 + 32, P(4), 256);
			break;
		case PLAY:	/* a spade */
			line(x * 16 + 88, P(1.5), x * 16 + 44, P(5), 7, L(9));
			disc(x * 16 + 36, P(6), 26, 26, L(13), 256);
			break;
		case MOP:
			mop(x, 2);
			break;
		default: {	/* the moon */
			static const uint16_t moon[] = { 0x0E, 0x1C, 0x18, 0x18, 0x1C, 0x0E };
			bits(x, 2, moon, 6, 5, L(13));
		}
		}
		text(x + 8, 3, s->sel == REST && asleep ? "Wake" : lines[s->sel], L(13), 9);
		for (int i = 0; i < NLINES; i++)
			px(26 + 3 * i, 10, i == s->sel ? L(14) : L(4), 256);
	} else if (s->stats && now - s->key < 3000) {
		bar(1, pet.food, FULL);
		bar(5, pet.fun, 100);
		bar(9, pet.energy, 100);
		disc(P(16), P(2), P(1.5), P(1.5), L(11), 256);		/* meat */
		static const uint16_t face[] = { 5, 0, 7 }, moon[] = { 6, 4, 6 };
		bits(15, 4, face, 3, 3, L(11));
		bits(15, 8, moon, 3, 3, L(11));
	} else if (s->stats) {
		char b[12];
		text(16, 0, days(b), L(13), 12);
		for (int i = 0; i < NTREASURES; i++)
			for (int j = 0; j < 4; j++)
				px(16 + 4 * i + (j & 1), 7 + (j >> 1), pet.finds >> i & 1 ? L(14) : L(2), 256);
	}
}

static void eat(int t)
{
	struct look p = normal();
	int full = t > 3500, chew = t > 900 && t < 3300, n = lim((t - 900) / 600, 0, 4);
	p.cx = 14;
	p.lx = !full;
	p.ly = !full;
	p.lid = full && t < 4600 ? 16 : 0;
	p.mouth = t < 900 ? ramp(t, 0, 800) / 18 : chew ? 8 + wave(t - 900, 600) / 16 : 0;
	p.sq = p.mouth;
	p.wide -= lim(pet.food - FULL, 0, MEAL) * 2 * (4 - n) / 4;	/* bite by bite */
	if (full && t < 4600 && pet.food <= 125)
		p.base -= t / 200 & 1;
	if (full && pet.food > 150) {	/* too much */
		p.cx += t / 60 & 1;
		p.lid = 0;
		p.small = 1;
	}
	draw_pet(&p);
	if (t < 3300)
		meat(P(40) - (P(38) - (p.cx * 16 + (ages[p.age].w + p.wide) / 2)) * ease(t, 0, 800) / 256,
		     P(7), 256 - n * 64);
	for (int i = 0; i < 5 && chew; i++) {	/* crumbs */
		int k = (t + i * 113) % 600;
		px(p.cx + 6 + i + k / 170, 8 + (k - 200) / 130, L(9), 256 - k / 3);
	}
	if (t > 5000) {
		if (pet.food >= BURSTS)
			die(BURST);
		s->x = s->to = 14;
		go(HOME);
	}
}

static void clean(int t)
{
	struct look p = normal();
	int x = 44 - t / 55;
	for (int i = 0; i < pet.dirt; i++)
		if (41 - 5 * i < x)
			dropping(41 - 5 * i, t);
	p.cx = 8;
	p.lx = 1;
	p.wide = lim(p.wide, 0, 32);
	p.mood = p.glow = 16;
	draw_pet(&p);
	if (x > 15)
		mop(x + (wave(t, 300) > 0), 5);
	for (int i = 0; i < 4 && x < 34; i++)	/* it sparkles */
		px(18 + i * 7, 2 + i * 5 % 8, L(8) + wave(t + i * 170, 500) / 2, 256);
	if (t > 2100) {
		pet.dirt = 0;
		pet.flies = 0;
		pet.gut = 0;
		dirty = 1;
		s->x = s->to = 8;
		go(HOME);
	}
}

/* ---- digging: seven places, something under one of them. A hole is the
 * brighter the nearer it is */
#define NPLACES	7
#define NDIGS	3
#define PLACE(i) (16 + 4 * (i))		/* its first column, of three */
static const uint8_t warm[NPLACES] = { L(15), L(11), L(8), L(5) };	/* else dark */

static void dig_start(void)
{
	go(DIG);
	s->treasure = rnd(NPLACES);
	s->dug = s->at = s->digs = s->digging = 0;
}

static void dig(int t)
{
	struct look p = normal();
	int found = 0, X = PLACE(s->at) + 1, home_x = 6;
	p.cx = home_x;
	p.lx = 1;
	p.ly = 1;
	p.wide = lim(p.wide, 0, 16);
	for (int x = 15; x < W; x++)
		for (int y = 8; y < H; y++)
			px(x, y, (y == 8 ? L(2) : L(1)) + ((x * 7 + y * 5) % 4 == 0) * 10, 256);
	if (s->digging) {
		if (t < 400) {
			p.cx += (X - home_x) * t / 400;
			p.base -= 3 * t / 400 + 6 * t / 400 * (400 - t) / 400;
		} else if (t < 1300) {
			p.cx = X;
			p.base = 8 - (t / 90 & 1);
			p.lx = 0;
			p.sq = 40;
			if (t > 900)
				s->dug |= 1 << s->at;
		} else if (s->at != s->treasure) {
			int k = lim(t - 1300, 0, 400);
			p.cx = X + (home_x - X) * k / 400;
			p.base = 8 + 3 * k / 400 - 6 * k / 400 * (400 - k) / 400;
			if (t > 1700) {
				s->digging = 0;
				if (s->digs == NDIGS) {	/* where it was */
					s->prize = 255;
					go(FOUND);
				} else {
					while (s->dug >> s->at & 1)
						s->at = (s->at + 1) % NPLACES;
				}
			}
		} else {
			p.cx = X;
			p.base = 8;
			found = 1;
		}
	}
	for (int i = 0; i < NPLACES; i++)
		if (s->dug >> i & 1)
			for (int j = 0; j < 6; j++)
				px(PLACE(i) + j % 3, 8 + j / 3, warm[abs(i - s->treasure)], 256);
	for (int i = 0; i < 12 && s->digging; i++) {	/* earth flies */
		int k = t - 400 - i * 70, d = i & 1 ? 1 : -1, v = 12 + i * 5 % 11;
		if (k > 0 && k < 450)
			disc(X * 16 + 8 + d * (48 + v * k / 90), P(8) - v * k / 60 + k * k / 1040, 10, 10, L(8), 256);
	}
	draw_pet(&p);
	if (!s->digging)
		for (int w = 0; w < 3; w++)
			for (int e = w - 2; e <= 2 - w; e++)
				px(X + e, 3 + (t / 250 & 1) + w, L(14), 256);
	if (found) {
		int r = rnd(6);
		pet.fun = lim(pet.fun + 35, 0, 100);
		if (r > 1) {		/* the one it hasn't got, more likely than not */
			r = rnd(NTREASURES);
			if (pet.finds >> r & 1)
				r = rnd(NTREASURES);
			pet.finds |= 1 << r;
			s->prize = r;
		} else if (r) {
			s->prize = BOOT;
		} else {
			s->prize = SNACK;
			if (pet.food < FULL)
				pet.food = lim(pet.food + 10, 0, FULL);
		}
		dirty = 1;
		go(FOUND);
	}
}

static void found(int t)
{
	struct look p = normal();
	int lost = s->prize == 255;
	p.cx = 6;
	p.wide = lim(p.wide, 0, 16);
	p.lx = 1;
	p.ly = 0;
	if (lost) {
		p.lid = 5;
		p.smile = 0;
		p.droop = 13;
	} else if (s->prize != BOOT) {
		p.mouth = 11;
		p.base -= t / 220 & 1;
	}
	draw_pet(&p);
	if (lost) {
		for (int x = 15; x < W; x++)
			for (int y = 8; y < H; y++)
				px(x, y, L(1.5), 256);
		if (t / 250 & 1)
			for (int j = 0; j < 6; j++)
				px(PLACE(s->treasure) + j % 3, 8 + j / 3, L(15), 256);
	} else {
		int y = 9 - (8 * ease(t, 0, 500) >> 8);
		if (s->prize == SNACK)
			meat(P(17), y * 16 + P(2.5), 256);
		else
			for (int j = 0; j < 7; j++)
				for (int i = 0; i < 7; i++)
					if (things[s->prize].b[j] >> (6 - i) & 1)
						px(15 + i, y + j, L(14) - 14 * j - (i > 3) * L(2), 256);
		if (t > 500)
			text(24, 3, things[s->prize].name, L(13), (t - 500) / 80);
		int tw = t / 160 & 3;		/* it twinkles */
		if (t > 500 && s->prize != BOOT)
			px(14 + (tw & 1) * 8, tw & 2 ? 9 : 1, L(15), 256);
	}
	if (t > (lost ? 2200 : 3600)) {
		s->x = s->to = 6;
		go(HOME);
	}
}

/* ---- the end */

static int fly_n;	/* bites so far */
static int8_t end_x;	/* where, px */
static int melt;	/* of 256 */

static int melted(int x, int y)
{
	int top = P(2) + (P(9) * melt >> 8) + vis_sin(x * 78 + 40) / 6 + vis_sin(x * 126) / 9;
	return melt && y * 16 + 8 < top;
}

/* dx, dy from its foot, radius in 1/16 px */
static const int8_t bites[12][3] = {
	{ 90, -96, 30 }, { -80, -48, 32 }, { 77, -24, 34 }, { -58, -115, 35 }, { 0, -10, 27 },
	{ 51, -127, 32 }, { -80, -8, 35 }, { 19, -127, 36 }, { -38, -24, 27 }, { 72, -64, 29 },
	{ -70, -86, 30 }, { 32, -16, 32 },
};
static int bitten(int x, int y)
{
	for (int i = 0; i < fly_n; i++) {
		int dx = (x - end_x) * 16 - bites[i][0], dy = y * 16 + 8 - P(11) - bites[i][1];
		if (dx * dx + dy * dy < bites[i][2] * bites[i][2])
			return 1;
	}
	return 0;
}

static int burst(int t)		/* overfed */
{
	if (t < 900) {
		struct look p = normal();
		p.cx = 22 + (t / 40 & 1);
		p.wide += ease(t, 0, 800) / 5;
		p.grow = 256 + ease(t, 0, 800) / 6;
		p.lx = p.ly = p.lid = p.smile = 0;
		p.mood = 16;
		p.small = p.noant = 1;
		draw_pet(&p);
		return 0;
	}
	int k = t - 900;
	if (k < 100) {
		memset(s->cv, L(15), sizeof(s->cv));
		return 0;
	}
	uint32_t q = 0x2545F491;	/* the same mess every time: splashes that run down */
	for (int i = 0; i < 24; i++) {
		q = q * 1664525 + 1013904223;
		int x = (q >> 8) % (W * 16), y = (q >> 20) % P(9), r = 10 + (q >> 4) % 24;
		q = q * 1664525 + 1013904223;
		int v = L(6) + (q >> 8) % L(7), fall = 5 + (q >> 16) % 37, wait = (q >> 22) % 900;
		if (k < 60 + abs(x - P(22)) / 2)
			continue;
		int d = lim((k - 500 - wait) * fall / 900, 0, P(9));
		if (d)
			line(x, y, x, y + d, lim(r * 2 / 5, 4, 9), v * 3 / 4);
		disc(x, y, r, r, v, 243);
		disc(x, y + d, lim(r * 3 / 5, 4, 14), lim(r * 3 / 5, 4, 14), v, 256);
	}
	for (int i = 0; i < 16 && k < 1800; i++) {	/* and bits */
		int a = 6 + i * 8, v = 18 + 11 * (i * 5 % 7) / 7;
		int y = P(8) - vis_sin(a) * v * k / 7200 + k * (k / 16) / 71;
		if (y < P(11))
			disc(P(22) + vis_sin(a + 64) * v * k / 4960, y, 14, 14, L(13), 256);
	}
	/* the eye: three bounces, a roll, and it looks at you */
	static const struct { uint16_t from, to; uint8_t high; } hop[] = {
		{ 0, 900, P(9) }, { 900, 1400, P(4) }, { 1400, 1700, P(1.6) } };
	int e = k - 100, y = P(8.6), x = P(22) + (P(11) * ease(e, 0, 2300) >> 8);
	for (int i = 0; i < 3; i++)
		if (e >= hop[i].from && e < hop[i].to) {
			int u = ramp(e, hop[i].from, hop[i].to);
			y -= (hop[i].high * 4 * u >> 8) * (256 - u) >> 8;
		}
	disc(x, y, P(3), P(3), 0, 205);
	if (e < 2500) {
		eyeball(x, y, P(2.3), e * 256 / 1070, 0);
	} else {
		disc(x, y, P(2.3), P(2.3), L(15), 256);
		disc(x, y, e / 260 % 5 ? 18 : 11, e / 260 % 5 ? 18 : 11, 0, 256);
	}
	dim(256 - ramp(k, 3900, 4400));
	return k > 4400;
}

static int starve(int t)	/* it runs off its bones */
{
	int cx = P(20.5), thin = ease(t, 0, 2000);
	melt = ease(t, 2300, 4900);
	end_x = 20;
	if (melt)
		for (int x = 5; x < 36; x++) {	/* the puddle */
			int d = abs(x * 16 + 8 - cx) * 256 / (P(5) + (P(8) * melt >> 8));
			if (d < 256)
				px(x, 10, L(4) + wave(t + x * 330, 2500) / 5, (256 - d) * melt >> 7 > 256 ? 256 : (256 - d) * melt >> 7);
		}
	if (melt > 12)
		skull(16, L(12) * lim(melt * 4, 0, 256) >> 8);
	if (melt < 250) {
		struct look p = normal();
		p.cx = 20;
		p.age = ADULT;
		p.wide = -(P(4) * thin >> 8) + (P(3) * melt >> 8);
		p.mood = 4 + melt / 40;
		p.noeye = p.noant = 1;
		p.smile = 0;
		p.gone = melted;
		draw_pet(&p);
		for (int i = 0; i < 5 && melt; i++) {	/* drops */
			int k = (t + i * 277) % 700;
			disc(cx - P(4) + i * 34, P(3) + k / 5, 9, 9, L(9), 256 - melt * 3 / 4);
		}
	}
	/* the eye sinks, hangs from its nerve, falls and rolls away */
	int out = ease(t, 4300, 5200), fall = ramp(t, 5900, 6200), roll = ease(t, 6200, 7700);
	int x = cx + (P(3.8) * out >> 8), y = P(6) + (P(1.6) * out >> 8);
	if (!fall) {
		if (out == 256)
			x += wave(t - 5200, 1190) / 11;
		if (out)
			line(cx, P(6), x, y, 7, L(6));
		eyeball(x, y, P(2.2) - (8 * thin >> 8), 64, 0);
	} else {
		line(cx, P(6), cx + 18, P(8.2), 6, L(5));
		eyeball(cx + P(4.3) + (P(15) * roll >> 8), y + (P(1.7) * (fall * fall >> 8) >> 8),
			P(1.8), 64 + roll * 5 / 2, 0);
	}
	dim(256 - ramp(t, 8100, 8600));
	return t > 8600;
}

static int eaten(int t)		/* never cleaned: the flies */
{
	dropping(33, t);
	dropping(6, t + 250);
	fly_n = lim((t - 1800) / 330, 0, 12);
	end_x = 20;
	if (fly_n)
		skull(16, L(6) + (L(6) * ease(t, 7200, 7700) >> 8));
	if (fly_n < 12) {
		struct look p = normal();
		p.cx = 20;
		p.age = ADULT;
		p.mood = 6;
		p.wide = 0;
		p.noeye = 1;
		p.noant = fly_n > 2;
		p.droop = 13;
		p.glow = 2;
		p.smile = 0;
		p.mouth = fly_n ? 13 : 0;
		p.gone = bitten;
		draw_pet(&p);
	}
	int lift = ease(t, 6600, 8500), ex = P(20.5) + (P(26) * (lift * lift >> 8) >> 8);
	int ey = P(5.9) - (P(3.2) * lim(2 * lift, 0, 256) >> 8) + (lift ? wave(t, 440) / 20 : 0);
	eyeball(ex, ey, P(2.2), t < 5700 ? t * 256 / 1630 : 64, 0);
	for (int i = 0; i < lim(t / 350, 0, 9); i++) {
		int x, y;
		if (lift && i < 2) {	/* these two carry off the eye */
			x = (ex >> 4) - 2 + 4 * i;
			y = (ey - P(2.4)) >> 4;
		} else {
			x = 20 + (144 + vis_sin(i * 85) * 48 / 127) * wave(t + i * 530, 1950 + i * 232) / 127 / 16;
			y = 5 + wave(t + i * 530, 1445 + i * 182) / 27;
		}
		px(x, y, L(15), 256);
		px(x + ((t / 50 + i) & 1 ? 1 : -1), y - (t / 50 & 1), L(6), 256);
	}
	dim(256 - ramp(t, 8400, 8800));
	return t > 8800;
}

static void grave(int t)
{
	static const char *const why[] = { "Burst", "Starved", "Eaten" };
	int top = P(11) - (P(9) * ease(t, 0, 600) >> 8);
	for (int y = 0; y < H; y++)
		for (int x = 3; x < 13; x++) {
			int d = y * 16 + 8 - top, dx = abs(x * 16 + 8 - P(8));
			if (d < 0 || dx > P(4.6) || (d < P(4) && dx * dx * 3 / 4 + (P(4) - d) * (P(4) - d) > P(4) * P(4)))
				continue;
			px(x, y, L(4) + (12 - x) * 7, 256);
		}
	line(P(8), top + P(2), P(8), top + P(6.5), 7, 0);
	line(P(6.2), top + P(3.5), P(9.8), top + P(3.5), 7, 0);
	if (t > 500) {
		int n = (t - 500) / 110;
		char b[12];
		text(16, 1, why[pet.cause], L(14), n);
		text(16, 6, days(b), L(8), n - strlen(why[pet.cause]));
	}
}

/* ---------------------------------------------------------------- the backup */

/* ng misc 21, first byte the step, answered with one report
 *   'P' 'E' 'T' step status(int8) there(0/1) 0 0, then the pet, 32 bytes
 *  0 read
 *  1 set    a pet as read. status -1 = it's damaged, -4 = the last one is still
 *           being taken
 * In here `last` is how many minutes it still has to live to catch up (it does so
 * when it's next on show): so a restored pet carries on from the backup, however
 * long ago that was. */
uint8_t pet_cmd(uint8_t *val, uint16_t len)
{
	if (len < 1)
		return -2;
	int8_t st = 0;
	struct pet_state p;
	memset(&p, 0, sizeof(p));
	if (!loaded) {
		st = -8;		/* still starting up */
	} else if (in_wait) {
		st = -4;
	} else if (val[0] == 1) {
		if (len < 1 + sizeof(p)) {
			st = -2;
		} else {
			memcpy(&p, val + 1, sizeof(p));
			if (!pet_valid(&p) || p.seen > DEAD || p.dirt > 4 || p.fun > 100
			    || p.energy > 100 || p.last >= 60 * 1440) {
				st = -1;
			} else {
				in = p;
				in_wait = 1;
				pet_take_later();
			}
		}
	} else if (val[0]) {
		st = -1;
	} else {
		p = pet;
		uint32_t now = clock_min(), to = p.last + p.extra;
		p.last = now && p.last && now > to && now - p.last < 60 * 1440 ? now - to : 0;
		p.extra = 0;
		p.check = pet_check(&p);
	}
	uint8_t r[64] = { 'P', 'E', 'T', val[0], (uint8_t)st, p.magic == MAGIC };
	if (r[5])
		memcpy(r + 8, &p, sizeof(p));
	ng_send_reply(r, sizeof(r));
	return st;
}

void pet_take(void)
{
	if (!in_wait)
		return;
	uint32_t now = clock_min();
	pet = in;
	pet.last = now ? now - in.last : 0;
	up_ms = uptime_ms();
	fresh = dirty = 1;
	in_wait = 0;
	pet_save();
}

/* ----------------------------------------------------------- what demos.c calls */

void pet_init(void)
{
	rng ^= uptime_ms() * 2654435761u ^ clock_min() << 7;
	if (!rng)
		rng = 1;
	if (!loaded)
		pet_load();
	if (!started) {
		started = 1;
		up_ms = uptime_ms();
	}
	if (pet.magic != MAGIC)
		new_egg();
	fresh = 0;
	s->x = s->to = 22;
	go(HOME);
}

void pet_frame(void)
{
	if (fresh) {		/* another pet: whatever the last one was doing is over */
		fresh = 0;
		go(HOME);
	}
	int t = uptime_ms() - s->t0;
	uint32_t now = clock_min();
	catch_up(now);
	asleep = pet.stage != DEAD && pet.stage != EGG
		&& (pet.bed || (night(now ? (int)(now % 1440) : -1) && !pet.up));
	memset(s->cv, 0, sizeof(s->cv));

	/* something new that nobody has seen yet, once it's not busy */
	if (s->scene == HOME && pet.stage == DEAD)
		go(pet.seen == DEAD ? GRAVE : DIE), t = 0;
	else if (s->scene == HOME && pet.stage > BABY && pet.seen < pet.stage)
		go(GROW), t = 0;

	switch (s->scene) {
	case HATCH:	hatch(t); break;
	case GROW:	grow(t); break;
	case EAT:	eat(t); break;
	case CLEAN:	clean(t); break;
	case DIG:	dig(t); break;
	case FOUND:	found(t); break;
	case GRAVE:	grave(t); break;
	case DIE:
		if (pet.cause == BURST ? burst(t) : pet.cause == STARVED ? starve(t) : eaten(t)) {
			pet.seen = DEAD;
			dirty = 1;
			go(GRAVE);
		}
		break;
	default:
		if (pet.stage == EGG)
			egg(t);
		else
			home(t);
	}
	if (s->scene == HOME || s->scene == GRAVE)
		pet_save();	/* it blanks the LEDs for a moment: not in the middle of something */

	uint8_t col[H];
	for (int x = 0; x < W; x++) {
		for (int y = 0; y < H; y++)
			col[y] = lim((s->cv[y][x] + 8) >> 4, 0, 15);
		vis_put_column(x, col, H);
	}
	grey_active = 1;
}

/* a press that isn't for the menu: 1 = it was taken */
static int other_press(void)
{
	uint32_t now = uptime_ms();
	if (fresh)
		return 1;
	if (s->scene == GRAVE) {
		if (now - s->t0 > 2500) {	/* long enough to read it */
			new_egg();
			go(HOME);
		}
		return 1;
	}
	if (s->scene == HOME && pet.stage == EGG) {
		s->taps++;
		return 1;
	}
	return pet.stage == DEAD || (s->scene != HOME && s->scene != DIG)
		|| (s->scene == DIG && s->digging);
}

void pet_pick(void)
{
	if (other_press())
		return;
	if (s->scene == DIG) {
		do
			s->at = (s->at + 1) % NPLACES;
		while (s->dug >> s->at & 1);
		return;
	}
	if (s->menu) {
		s->sel = (s->sel + 1) % NLINES;
	} else {		/* what it needs most comes first */
		s->sel = asleep ? REST : pet.dirt > 2 ? MOP
			: pet.food <= pet.fun && pet.food < 80 ? FEED
			: pet.energy < 20 ? REST : pet.dirt ? MOP : PLAY;
		s->menu = 1;
		s->stats = 0;
	}
	s->key = uptime_ms();
}

void pet_do(void)
{
	if (other_press())
		return;
	if (s->scene == DIG) {
		s->digging = 1;
		s->digs++;
		s->t0 = uptime_ms();
		return;
	}
	if (!s->menu) {
		s->stats = !s->stats;
		s->key = uptime_ms();
		return;
	}
	int was = asleep;
	if (s->sel != REST || was) {	/* up it gets */
		asleep = pet.bed = 0;
		pet.up = 30;
	}
	dirty = 1;
	switch (s->sel) {
	case FEED:
		pet.food += MEAL;
		pet.starving = 0;
		go(EAT);
		break;
	case PLAY:
		dig_start();
		break;
	case MOP:
		go(CLEAN);
		break;
	default:
		if (!was) {
			asleep = pet.bed = 1;
			pet.up = 0;
		}
		go(HOME);
	}
}
