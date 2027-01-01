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
#include "font3x5.h"
#include "ngctrl.h"
#include "demos.h"
#include "data.h"
#include "fontmini.h"
#include "font4x6.h"
#include "leddrv.h"
#include "rtc.h"
#include "ISP583.h"
#include <stddef.h>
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
enum { BURST, STARVED, EATEN, SETTLED };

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

/* its money, from v81; saved right after it, with a checksum of its own: a pet
 * from before, or in an older backup, just hasn't got one yet */
static struct purse {
	uint8_t magic, check;
	uint8_t debt;		/* $, 0 = none */
	uint8_t warned;		/* the shark has said it's the last hour */
	uint16_t cash;		/* $ */
	uint16_t due;		/* minutes until the shark wants it */
	uint32_t more;		/* 5 bits a treasure: how many besides the first */
} purse __attribute__((aligned(4)));
#define PURSE_EEPROM	(PET_EEPROM + sizeof(pet))
#define PURSE_MAGIC	0x24
_Static_assert(PURSE_EEPROM + sizeof(purse) <= HIGHSCORE_EEPROM_OFFSET, "last page");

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
#define CASH_START	10
#define CASH_MAX	999	/* what there's room for */
#define WAGE		3	/* a day */
#define LOAN		20
#define DEBT		35
#define LOAN_MIN	(3 * 60)	/* day and night */
#define LAST_MIN	30	/* more, once it has warned */

static uint8_t loaded, started, dirty;
static struct { struct pet_state pet; struct purse purse; } in;	/* a pet from a backup, */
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

static uint8_t check_of(const void *of, unsigned n, unsigned skip)
{
	const uint8_t *b = of;
	uint8_t c = 0x96;
	for (unsigned i = 0; i < n; i++)
		if (i != skip)
			c = (uint8_t)((c << 1 | c >> 7) ^ b[i]);
	return c;
}

static uint8_t pet_check(const struct pet_state *p)
{
	return check_of(p, sizeof(*p), offsetof(struct pet_state, check));
}

static uint8_t purse_check(const struct purse *p)
{
	return check_of(p, sizeof(*p), offsetof(struct purse, check));
}

static int pet_valid(const struct pet_state *p)
{
	return p->magic == MAGIC && p->check == pet_check(p) && p->stage <= DEAD
		&& p->cause <= SETTLED;
}

static int purse_valid(const struct purse *p)
{
	return p->magic == PURSE_MAGIC && p->check == purse_check(p) && p->cash <= CASH_MAX;
}

static void new_purse(struct purse *p)
{
	memset(p, 0, sizeof(*p));
	p->magic = PURSE_MAGIC;
	p->cash = CASH_START;
}

static void earn(int n)
{
	purse.cash = purse.cash + n > CASH_MAX ? CASH_MAX : purse.cash + n;
	dirty = 1;
}

/* at boot; without one there's an egg the first time it's on show */
void pet_load(void)
{
	loaded = 1;
	EEPROM_READ(PET_EEPROM, &pet, sizeof(pet));
	if (!pet_valid(&pet))
		memset(&pet, 0, sizeof(pet));
	EEPROM_READ(PURSE_EEPROM, &purse, sizeof(purse));
	if (!purse_valid(&purse))
		new_purse(&purse);
}

void pet_save(void)
{
	if (!dirty)
		return;
	dirty = 0;
	pet.check = pet_check(&pet);
	purse.check = purse_check(&purse);
	uint8_t b[sizeof(pet) + sizeof(purse)];
	memcpy(b, &pet, sizeof(pet));
	memcpy(b + sizeof(pet), &purse, sizeof(purse));
	data_last_page_write(PET_EEPROM, b, sizeof(b));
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
	new_purse(&purse);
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
	if (pet.age % 1440 == 0)
		earn(WAGE);
	/* at the end of its time the shark first has to be seen: see remind() */
	if (purse.debt) {
		if (purse.due > LOAN_MIN)	/* it was three days in v81 */
			purse.due = LOAN_MIN;
		if (purse.due)
			purse.due--;
		else if (purse.warned && pet.stage != DEAD)
			die(SETTLED);
	}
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
enum { HOME, HATCH, GROW, EAT, CLEAN, BET, HAND, SHOP, ASK, PAID, REMIND, DIE, GRAVE, SLOTS, RUSH, TICKLED };
#define HANDMAX	12
static struct show {
	uint8_t cv[H][W];	/* the levels */
	uint8_t scene;
	uint8_t menu, sel;	/* the menu shows; the line */
	uint8_t stats;		/* the bars show */
	uint8_t taps;		/* on the egg */
	int8_t x, to;		/* where it is, and walks to, px */
	int8_t lx, ly;		/* where it looks */
	uint8_t meal;		/* how much it's eating */
	uint8_t item;		/* in the shop */
	uint8_t stake;		/* 0: $1, 1: $5, 2: all of it, 3: leave */
	uint8_t ph;		/* the hand, or the shark: how far it is */
	uint8_t nme, nhe, me[HANDMAX], he[HANDMAX];	/* cards, 1-13 */
	uint8_t natural;
	uint16_t bet;
	int16_t won;
	uint8_t got, fresh, seed;	/* the slots: three of these; its first one */
	uint8_t top, low;	/* what the buttons do now; 0: nothing */
	uint8_t left;		/* the clock is on that side */
	uint32_t moved;		/* since */
	uint32_t told;		/* the cash shows in the shop since */
	uint32_t sure;		/* and it has asked */
	uint32_t fin;		/* when the shark shows itself again */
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
static void bits(int x, int y, const uint32_t *b, int n, int w, int v)
{
	for (int j = 0; j < n; j++)
		for (int i = 0; i < w; i++)
			if (b[j] >> (w - 1 - i) & 1)
				px(x + i, y + j, v, 256);
}

/* like fb_puts_small() in main.c; returns the x after it. most: letters */
/* the mini font; its $ looks like a 5, so that one is the games' */
static int text(int x, int y, const char *t, int v, int most)
{
	for (; *t && most-- > 0; t++) {
		const uint8_t *g = *t == '$' ? font3x5['$' - ' '] : font_mini[*t - ' '];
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

static char *num(char *p, int n)
{
	for (int d = 1000, on = 0; d; d /= 10)
		if (on |= n >= d || d == 1)
			*p++ = '0' + n / d % 10;
	*p = 0;
	return p;
}

/* n with "day" or "days"; 12 characters */
static char *days(char *b, int n)
{
	strcpy(num(b, n), n == 1 ? " Day" : " Days");
	return b;
}

/* its age, "1d 23h"; from 100 days on there's no room for the space. 12 characters */
static char *age_text(char *b)
{
	char *p = num(b, pet.age / 1440);
	*p++ = 'd';
	if (pet.age < 100 * 1440)
		*p++ = ' ';
	strcpy(num(p, pet.age % 1440 / 60), "h");
	return b;
}

/* before, "$" and n: 12 characters */
static int dollars(int x, int y, const char *before, int n, int v)
{
	char b[12];
	strcpy(b, before);
	char *p = b + strlen(b);
	*p++ = '$';
	num(p, n);
	return text(x, y, b, v, 12);
}

/* what the buttons do, at the right edge, where they are */
enum { NEXT = 1, DO, HIT, STAY, NO };
static void keys(int top, int low)
{
	s->top = top;
	s->low = low;
}

/* room: the rest goes to the left for it, and the pet's left side out of the
 * picture. Also while there's nothing to press: nothing jumps about */
static void draw_keys(int room)
{
	static const uint8_t sign[][3] = { { 12, 9, 3 }, { 1, 10, 4 }, { 5, 7, 5 }, { 3, 2, 6 },
		{ 9, 6, 9 } };
	if (room)
		for (int y = 0; y < H; y++) {
			memmove(s->cv[y], s->cv[y] + 4, W - 4);
			memset(s->cv[y] + W - 4, 0, 4);
		}
	for (int i = 0; s->top && i < 24; i++) {
		int y = i / 4;
		if (sign[(y < 3 ? s->top : s->low) - 1][y % 3] >> (3 - i % 4) & 1)
			px(W - 4 + i % 4, y < 3 ? 1 + y : 4 + y, L(15), 256);
	}
	s->top = 0;
}

/* one row from x0 to x1, 1/16 px, with soft ends */
static void span(int y, int x0, int x1, int v, int a)
{
	for (int x = lim(x0 >> 4, 0, W); x < W && x * 16 < x1; x++)
		px(x, y, v, (lim(x * 16 + 16, x0, x1) - lim(x * 16, x0, x1)) * a >> 4);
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
		/* a dark edge, or skin and eye are a blur; more eats the head and mouth,
		 * and there's less of a baby to take from */
		disc(cx, ey * 16 + 8, r + 16, r + 16, 0, p->age == BABY ? 100 : 200);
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
		int m = mw * 13 / 256, up = (my >> 4) - 1;
		if (p->age == CHILD && p->smile) {
			/* broad, and skin above it: with the eye's dark edge right
			 * on top it looked like bags under the eye */
			m++;
			for (int x = p->cx - m; x <= p->cx + m; x++)
				px(x, up, SKIN(x * 16 + 8, up * 16 + 8), 256);
		}
		for (int x = p->cx - m; x <= p->cx + m; x++)
			px(x, my >> 4, p->wild && x & 1 ? L(13) : 0, 205);
		if (p->smile) {
			px(p->cx - m - 1, up, 0, 200);
			px(p->cx + m + 1, up, 0, 200);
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

static const uint32_t skull_bone[8] = { 0x7C, 0xFE, 0x183, 0x183, 0x82, 0xEE, 0x54, 0x54 };
static const uint32_t skull_hole[8] = { 0, 0, 0x7C, 0x7C, 0x7C, 0x10, 0, 0 };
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

static const char *const lines[] = { "Feed", "Cards", "Slots", "Tickle", "Clean", "Sleep", "Shop", "Pay" };
enum { FEED, PLAY, REELS, TICKLE, MOP, REST, SHOPS, PAY };

/* paying the shark is there when there's enough to */
static int nlines(void)
{
	return purse.debt && purse.cash >= purse.debt ? PAY + 1 : PAY;
}

/* a card, 5 x 5: 1-13, 0 = its back */
static void card(int x, int y, int c)
{
	/* 3 x 5, square ones: a Q isn't a 9, and an A isn't an 8 */
	static const uint16_t face[] = { 0x2BED, 0x73E7, 0x73CF, 0x5BC9, 0x79CF, 0x79EF, 0x7249,
		0x7BEF, 0x7BCF, 0, 0x126F, 0x2B51, 0x5BAD };
	static const uint32_t ten[] = { 0x17, 0x15, 0x15, 0x15, 0x17 };
	for (int i = 0; i < 25; i++)
		px(x + i % 5, y + i / 5, c ? L(3) : i & 1 ? L(2) : L(6), 256);
	if (c == 10)
		bits(x, y, ten, 5, 5, L(15));
	else if (c)
		for (int i = 0; i < 15; i++)
			if (face[c - 1] >> (14 - i) & 1)
				px(x + 1 + i % 3, y + i / 3, L(15), 256);
}

static void mop(int x, int y)		/* px */
{
	line(x * 16 + 88, y * 16 + 4, x * 16 + 48, y * 16 + 60, 7, L(9));
	for (int i = 0; i < 5; i++) {
		px(x + i, y + 4, L(13), 256);
		if (!(i & 1))
			px(x + i, y + 5, L(13), 256);
	}
}

/* the treasures, 7 x 7, and what the shop gives for them */
static const struct { char name[6]; uint8_t worth, b[7]; } things[NTREASURES] = {
	{ "Gem",   80, { 0x1C, 0x3E, 0x7F, 0x7F, 0x3E, 0x1C, 0x08 } },
	{ "Bone",  4,  { 0x06, 0x07, 0x0F, 0x1C, 0x78, 0x70, 0x30 } },
	{ "Key",   10, { 0x00, 0x30, 0x48, 0x4F, 0x4B, 0x30, 0x00 } },
	{ "Ring",  40, { 0x08, 0x1C, 0x22, 0x41, 0x41, 0x22, 0x1C } },
	{ "Crown", 150, { 0x00, 0x49, 0x6B, 0x7F, 0x7F, 0x7F, 0x00 } },
	{ "Star",  20, { 0x08, 0x1C, 0x7F, 0x3E, 0x3E, 0x77, 0x41 } },
};
#define STEAK_PRICE	3
#define STEAK		35

/* ------------------------------------------------------------- the scenes */

static void go(int scene)
{
	s->scene = scene;
	s->t0 = uptime_ms();
	s->menu = s->stats = 0;
	s->key = s->t0;
}

static void sweat(int x, uint32_t t)
{
	int k = t % 1250;
	px(x, 4 + k / 200, L(14), 256 - k / 5);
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

/* the 4x6 font: 5 rows, digits 3 wide */
static void small(int x, int y, const char *t, int v)
{
	for (; *t; t++)
		for (const struct font4x6 *g = font4x6; g < font4x6 + FONT4X6_N; g++) {
			if (g->c != *t)
				continue;
			for (int j = 0; j < g->w * 5; j++)
				if (g->col[j / 5] >> j % 5 & 1)
					px(x + j / 5, y + j % 5, v, 256);
			x += g->w + 1;
		}
}

/* the time, dim, in the corner it isn't in: they change sides */
static void corner_clock(uint32_t now)
{
	int m = clock_min() % 1440, h = m / 60;
	if (!clock_min())		/* not set */
		return;
	m %= 60;
	char b[6] = { '0' + h / 10, '0' + h % 10, ':', '0' + m / 10, '0' + m % 10 };
	if (s->left ? s->x < 21 : s->x > 22) {
		s->left = !s->left;
		s->moved = now;
	}
	int k = lim(now - s->moved, 0, 600), left = k < 300 ? !s->left : s->left;
	int v = (asleep ? L(5) : L(7)) * abs(k - 300) / 300;
	int x = left ? 0 : W - 17;	/* digits are 3 wide, the colon 1 */
	for (int i = 0; i < 17 * 5; i++)	/* nothing rises into it */
		px(x + i % 17, i / 17, 0, 256);
	small(x, 0, b, v);
}

/* a human one, from the right, seen from above: the nail, with skin all around
 * it, is what makes it a finger. tip: where it ends, y: its middle there, 1/16
 * px; end: the last column */
static void finger(int tip, int y, int end)
{
	for (int x = lim(tip >> 4, 0, W); x < end; x++) {
		int u = x * 16 + 8 - tip, r = P(3.6);	/* how far from the tip */
		int c = P(5.5) + (y - P(5.5)) * lim(P(18) - u, 0, P(18)) / P(18);
		if (u < P(3.6))
			for (r = 0; (P(3.6) - u) * (P(3.6) - u) + r * r < P(3.6) * P(3.6); r += 2);
		if (u > P(12))		/* the knuckle */
			r += lim(u - P(12), 0, P(3)) / 3;
		for (int j = 0; j < H; j++) {
			int d = j * 16 + 8 - c, a = abs(d), v = L(8) - a * 5 / 4 - d / 3;
			/* the nail is round at its root, with a dark edge around */
			int n = u - P(3.6), o = n > 0 ? n * n * 2 / 3 + a * a : a * a;
			if (u > P(1) && o < P(2.6) * P(2.6))
				v = L(2);
			if (u > P(1) && o < P(1.75) * P(1.75))
				v = u > P(5) ? L(9) : L(15);
			if (a < P(1.8) && (u >> 4 == 9 || u >> 4 == 11))
				v = L(2);	/* the creases at the joint */
			px(x, j, v, lim(r - a + 8, 0, 16) * 16);
		}
	}
}

static void tickled(int t)
{
	struct look p = normal();
	int on = t > 1000 && t < 4000, k = t - 1000;
	p.cx = 21;
	p.wide = 0;
	p.lx = 1;
	p.ly = p.lid = p.droop = 0;
	p.smile = 1;
	if (on) {		/* it can't stop laughing */
		p.noeye = 1;
		p.mood = p.glow = 16;
		p.mouth = 9 + wave(k, 190) / 20;
		p.sq = 12 + wave(k, 190) / 8;
		p.base -= k / 95 & 1;
		p.cx -= k / 380 & 1;
	}
	draw_pet(&p);
	if (on) {
		int ey = (p.base * 16 - ages[p.age].h * (p.age == BABY ? 150 : 180) / 256) >> 4;
		for (int i = -2; i <= 2; i++)	/* its eye shut, like ^ */
			px(p.cx + i, ey + abs(i) - 1, 0, 256);
		for (int i = 0; i < 2; i++) {
			int n = (k + i * 450) % 900;
			text(1 + 3 * i + n / 300, 9 - n / 75, "Ha", L(15) * vis_sin(n * 128 / 900) / 127, 2);
		}
	}
	int in = 256 - ease(t, 0, 700) + ease(t, 4100, 4800);
	finger(P(21.5) + ages[p.age].w / 2 + in * P(20) / 256 + (on ? wave(k, 300) / 8 : 0),
	       P(5.5) + (on ? wave(k + 75, 300) / 6 : 0), W);
	if (t > 5300) {
		pet.fun = lim(pet.fun + 10, 0, 100);
		s->x = s->to = 21;
		dirty = 1;
		go(HOME);
	}
}

static void remind(int t);

static void home(int t)
{
	uint32_t now = uptime_ms();
	int slim = s->menu || s->stats;
	if (slim && now - s->key > (s->menu ? 6000 : 9000)) {
		if (s->stats && purse.debt) {	/* and then what it owes */
			go(REMIND);
			remind(0);
			return;
		}
		slim = s->menu = s->stats = 0;
	}

	int right = 37;		/* it keeps clear of its droppings */
	if (!slim)
		for (int i = 0; i < pet.dirt; i++) {
			dropping(41 - 5 * i, now + 300 * i);
			right -= i ? 5 : 3;
		}
	if (!slim)
		corner_clock(now);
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
		/* x, y. Those above row 8 make way for the clock; the others stay well
		 * below it, and not under its tens of minutes (10-12, 37-39) */
		static const uint8_t star[][2] = {
			{ 3, 1 }, { 8, 4 }, { 14, 1 }, { 19, 3 }, { 24, 1 },
			{ 29, 5 }, { 33, 2 }, { 38, 4 }, { 41, 1 },
			{ 2, 9 }, { 7, 8 }, { 34, 8 }, { 42, 9 },
		};
		if (!slim)
			for (int i = 0; i < 13; i++) {
				int x = star[i][0], y = star[i][1];
				/* each at its own speed, 1.9 to 3.6 s, so they never go together */
				if ((y > 7 || (s->left ? x > 18 : x < 26)) && !s->cv[y][x])
					px(x, y, 40 + wave(now + i * i * 331, 1900 + i * 617 % 1700) / 4, 256);
			}
		p.lid = 16;
		p.mood = 5;
		p.glow = 3 + wave(now, 3000) / 60;
		p.sq = 20 + wave(now, 3000) / 9;
	}
	draw_pet(&p);
	if (asleep && !slim)
		for (int i = 0; i < 3; i++) {	/* z */
			static const uint32_t z[] = { 7, 2, 7 };
			int k = (now + i * 1000) % 3000;
			/* not into the clock */
			bits(s->x + (!s->left && s->x > 10 ? -7 - k / 330 : 5 + k / 330), 5 - k / 430, z, 3, 3, vis_sin(k * 128 / 3000) * L(9) / 127);
		}
	if (!asleep && pet.food < 15 && !slim)
		sweat(s->x + 4, now);

	if (s->menu) {
		int x = 15 + (lim(200 - (int)(now - s->key), 0, 200) / 20);
		switch (s->sel) {
		case FEED:
			meat(x * 16 + 32, P(4), 256);
			break;
		case PLAY:
			card(x, 1, 1);
			card(x + 2, 4, 12);
			break;
		case MOP:
			mop(x, 2);
			break;
		case REELS:
			for (int i = 0; i < 9; i++)	/* three reels, 7 7 7 */
				px(x + i / 3 * 2 + 1, 3 + i % 3 * 2, i % 3 == 1 ? L(15) : L(6), 256);
			break;
		case TICKLE:
			finger(x * 16, P(4.5), x + 7);
			break;
		case SHOPS:
		case PAY:	/* a coin */
			disc(x * 16 + 48, P(5.5), P(3.4), P(3.8), L(5), 256);
			text(x + 2, 3, "$", L(15), 1);
			break;
		default: {	/* the moon */
			static const uint32_t moon[] = { 0x0E, 0x1C, 0x18, 0x18, 0x1C, 0x0E };
			bits(x, 2, moon, 6, 5, L(13));
		}
		}
		text(x + 8, 3, s->sel == REST && asleep ? "Wake" : s->sel == FEED && !purse.cash
			? "Broke" : lines[s->sel], L(13), 9);
		for (int i = 0; i < nlines(); i++)
			px(22 + 3 * i, 10, i == s->sel ? L(14) : L(4), 256);
		keys(NEXT, DO);
	} else if (s->stats && now - s->key < 3000) {
		bar(1, pet.food, FULL);
		bar(5, pet.fun, 100);
		bar(9, pet.energy, 100);
		static const uint32_t leg[] = { 6, 6, 1 }, face[] = { 5, 0, 7 }, bolt[] = { 1, 3, 2 };
		bits(15, 0, leg, 3, 3, L(11));
		bits(15, 4, face, 3, 3, L(11));
		bits(15, 8, bolt, 3, 3, L(11));
	} else if (s->stats && now - s->key < 6000) {
		char b[12];
		text(16, 0, age_text(b), L(13), 12);
		for (int i = 0; i < NTREASURES; i++)
			for (int j = 0; j < 4; j++)
				px(16 + 4 * i + (j & 1), 7 + (j >> 1), pet.finds >> i & 1 ? L(14) : L(2), 256);
	} else if (s->stats) {
		dollars(16, purse.debt ? 0 : 3, "", purse.cash, L(14));
		if (purse.debt)
			dollars(16, 6, "Owe ", purse.debt, L(8));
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
	p.wide -= lim(pet.food - FULL, 0, s->meal) * 2 * (4 - n) / 4;	/* bite by bite */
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
		     P(7), (256 - n * 64) * (s->meal > MEAL ? 330 : 256) >> 8);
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

#define CLEAN_PAYS	5	/* each */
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
	for (int i = 0; i < 4 && x < 34 && t < 1500 + 9999 * !pet.dirt; i++)	/* it sparkles */
		px(18 + i * 7, 2 + i * 5 % 8, L(8) + wave(t + i * 170, 500) / 2, 256);
	if (t > 1500 && pet.dirt)	/* it pays */
		dollars(24, 3, "+", CLEAN_PAYS * pet.dirt, L(14));
	if (t > (pet.dirt ? 2900 : 2100)) {
		earn(CLEAN_PAYS * pet.dirt);
		pet.dirt = 0;
		pet.flies = 0;
		pet.gut = 0;
		dirty = 1;
		s->x = s->to = 8;
		go(HOME);
	}
}


/* ---- blackjack: the pet deals, and stops at 17 */

static struct look seated(void)		/* on the left, at the table */
{
	struct look p = normal();
	p.cx = 6;
	p.wide = lim(p.wide, 0, 16);
	p.lx = 1;
	p.ly = 0;
	p.lid = lim(blink(uptime_ms()), p.lid, 16);
	return p;
}

static void sit(void)		/* and back home */
{
	s->x = s->to = 6;
	go(HOME);
}

static int idle(int ms)		/* nobody has pressed anything for so long */
{
	return uptime_ms() - s->key > (uint32_t)ms;
}

static int total(const uint8_t *c, int n)
{
	int sum = 0, ace = 0;
	for (int i = 0; i < n; i++) {
		sum += c[i] > 10 ? 10 : c[i];
		ace |= c[i] == 1;
	}
	return ace && sum <= 11 ? sum + 10 : sum;
}

#define LEAVE	3
static int stake(void)
{
	return s->stake == 2 ? purse.cash : lim(s->stake ? 5 : 1, 0, purse.cash);
}

static void bet(int t)
{
	(void)t;
	struct look p = seated();
	draw_pet(&p);
	if (s->stake == LEAVE) {
		text(18, 3, "Leave", L(14), 9);
	} else if (!purse.cash) {
		text(17, 0, "Win", L(9), 9);
		text(17, 6, "$1", L(13), 9);
	} else {
		dollars(16, 0, s->stake == 2 ? "All " : "Bet ", stake(), L(14));
		dollars(16, 6, "of ", purse.cash, L(6));
	}
	keys(NEXT, DO);
	if (idle(20000))
		sit();
}

static void play(void)		/* from the menu, or after a hand */
{
	s->stake = s->stake > 2 || stake() == 0 || (s->stake == 1 && purse.cash < 5) ? 0 : s->stake;
	s->ph = 0;
	go(purse.cash || purse.debt ? BET : ASK);
}

static void phase(int ph)
{
	s->ph = ph;
	s->t0 = uptime_ms();
}

enum { DEALING, YOURS, ITS, OVER };

static void deal(void)
{
	s->bet = stake();
	purse.cash -= s->bet;
	dirty = 1;
	s->nme = s->nhe = 2;
	for (int i = 0; i < HANDMAX; i++) {
		s->me[i] = 1 + rnd(13);
		s->he[i] = 1 + rnd(13);
	}
	go(HAND);
	phase(DEALING);
}

static void settle(void)	/* who won, and the money */
{
	int me = total(s->me, s->nme), he = total(s->he, s->nhe);
	int its = he == 21 && s->nhe == 2;
	s->natural = me == 21 && s->nme == 2 && !its;
	s->won = me > 21 ? -1 : he > 21 || me > he || s->natural ? 1
		: me < he || (its && s->nme > 2) ? -1 : 0;
	if (s->won > 0 && !s->bet)	/* broke: the way back */
		s->won = 1;
	else if (s->won > 0)
		s->won = s->bet + (s->natural ? (s->bet + 1) / 2 : 0);
	else if (s->won < 0)
		s->won = -s->bet;
	if (s->won >= 0)
		earn(s->bet + s->won);
	pet.fun = lim(pet.fun + 15, 0, 100);
	/* for nothing, somebody still wins */
	s->natural |= (me > 21 ? 0 : he > 21 || me > he ? 2 : me == he && !its ? 4 : 0);
	phase(OVER);
}

static void hit(void)
{
	if (s->ph != YOURS || uptime_ms() - s->t0 < 250 || s->nme == HANDMAX || total(s->me, s->nme) >= 21)
		return;
	s->nme++;
	phase(YOURS);
}

static void stand(void)
{
	if (s->ph == YOURS && uptime_ms() - s->t0 >= 250)
		phase(ITS);
}

/* a row of cards; new: the one still on its way, for so many ms */
static void cards(int y, const uint8_t *c, int n, int hidden, int new, int ms)
{
	int from = n > 4 ? n - 4 : 0;	/* the last four; the sum has them all */
	for (int i = from; i < n; i++) {
		int x = 13 + 6 * (i - from);
		if (i == new)
			x += (44 - x) * (256 - ease(ms, 0, 220)) >> 8;
		if (x < 39 || i != new)
			card(x, y, i == hidden ? 0 : c[i]);
	}
}

static void sum(int y, int n, int v)
{
	char b[8];
	num(b, n);
	small(n < 10 ? 41 : 37, y, b, v);
}

static void hand(int t)
{
	struct look p = seated();
	int nme = s->nme, nhe = s->nhe, me = total(s->me, nme), he = total(s->he, nhe);
	int win, push, hidden = 1;

	switch (s->ph) {
	case DEALING:	/* you, it, you, it */
		nme = lim((t + 600) / 600, 0, 2);
		nhe = lim((t + 300) / 600, 0, 2);
		cards(6, s->me, nme, -1, nme - 1, t - 600 * (nme - 1));
		cards(0, s->he, nhe, 1, nhe - 1, t - 300 - 600 * (nhe - 1));
		sum(6, total(s->me, nme), L(8));
		if (nhe)
			sum(0, total(s->he, 1), L(8));
		if (t > 1250)
			phase(me == 21 ? ITS : YOURS);
		draw_pet(&p);
		return;
	case YOURS:
		p.ly = 1;
		if (me >= 21 || nme == HANDMAX) {
			if (t > 700) {
				if (me > 21) {
					settle();
					hand(0);
					return;
				} else
					phase(ITS);
			}
		} else if (idle(90000)) {
			phase(ITS);
		}
		break;
	case ITS:
		hidden = t > 350 ? -1 : 1;
		if (t > 1000) {
			if (he < 17 && nhe < HANDMAX && !(me == 21 && s->nme == 2)) {
				s->nhe++;
				phase(ITS);
				s->t0 -= 350;	/* it's turned already */
			} else {
				settle();
				hand(0);
				return;
			}
		}
		if (nhe > 2)
			hidden = -1;
		if (he >= 15 && he < 17 && hidden < 0)
			sweat(12, uptime_ms());
		break;
	}
	win = s->ph == OVER && (s->natural & 2 || s->won > 0);
	push = s->ph == OVER && !win && s->natural & 4;
	if (s->ph == OVER) {
		hidden = me > 21 && nhe == 2 ? 1 : -1;
		if (win) {
			p.lid = 7;
			p.droop = 13;
			p.glow = 2;
			p.smile = 0;
			p.ly = 1;
			p.lx = 0;
		} else if (!push) {
			p.mouth = 11;
			p.base -= t / 220 & 1;
		}
	}
	draw_pet(&p);
	if (s->ph == OVER && t > 1900) {
		int v = t / 250 & 1 ? L(15) : L(9);
		if (s->natural & 1 && t < 3300) {
			text(18, 0, "Black", v, 9);
			text(18, 6, "jack!", v, 9);
		} else if (push || !s->won) {
			text(20, 3, push ? "Push" : win ? "Win" : "Lose", v, 9);
		} else {
			dollars(20, 3, win ? "+" : "-", abs(s->won), v);
		}
		if (t > (s->natural & 1 ? 4900 : 3500)) {
			if (s->bet || purse.cash)
				play();
			else	/* it has turned the shark down already */
				go(BET);
		}
		return;
	}
	int it = s->ph == ITS && nhe > 2 ? nhe - 1 : -1, all = hidden < 0;
	cards(6, s->me, nme, -1, s->ph == YOURS && nme > 2 ? nme - 1 : -1, t);
	cards(0, s->he, nhe, hidden, it, t - 350);
	if (s->ph == YOURS && me < 21 && nme < HANDMAX)
		keys(HIT, STAY);
	int on = s->ph != OVER || t / 200 & 1;
	sum(6, me, win && on && s->ph == OVER ? L(15) : L(8));
	sum(0, total(s->he, all ? nhe : 1), !win && !push && on && s->ph == OVER ? L(15) : L(8));
}

/* ---- the shop: a steak; and treasures can be sold there, not bought */

static void feed(void)
{
	pet.food = lim(pet.food + s->meal, 0, 250);
	pet.starving = 0;
	go(EAT);
}

/* ---- the slot machine: $1 a spin, and three of a treasure win it */

enum { CASH = NTREASURES, CHERRY, NSYM, BOLT = NSYM };	/* the bolt is the shop's */
static const uint8_t money[][7] = {
	{ 0x08, 0x3E, 0x68, 0x3E, 0x0B, 0x3E, 0x08 },
	{ 0x0C, 0x14, 0x22, 0x77, 0x77, 0x77, 0x22 },
	{ 0x06, 0x0C, 0x18, 0x3E, 0x0C, 0x18, 0x10 },
};
/* three of each, in 6000 spins; and two cherries. $0.51 of a dollar comes back
 * as money, and $1.01 as treasures, once they're sold */
static const uint16_t odds[NSYM] = { 16, 130, 80, 32, 8, 50, 100, 360 };
#define CHERRY2		960
#define CASH_PAYS	10
#define CHERRY_PAYS	3

/* pet.finds has the ones there are, as before v90; purse.more the rest */
#define MOST	32
static int count(int k)
{
	return pet.finds >> k & 1 ? 1 + (purse.more >> 5 * k & 31) : 0;
}

static void add(int k, int n)		/* one more, or one less */
{
	n += count(k);
	pet.finds &= ~(1 << k);
	purse.more &= ~(31u << 5 * k);
	if (n) {
		pet.finds |= 1 << k;
		purse.more |= (uint32_t)(n - 1) << 5 * k;
	}
}

/* 7 x 7; y in 1/16 px */
static void icon(int x, int y, int k, int v)
{
	const uint8_t *b = k < NTREASURES ? things[k].b : money[k - CASH];
	for (int i = 0; i < 49; i++) {
		int at = y + i / 7 * 16;
		if (!(b[i / 7] >> (6 - i % 7) & 1))
			continue;
		px(x + i % 7, at >> 4, v - 7 * (i / 7), 256 - (at & 15) * 16);
		px(x + i % 7, (at >> 4) + 1, v - 7 * (i / 7), (at & 15) * 16);
	}
}

/* what it will be is known when it starts, and saved then: s->got is the
 * symbol there are three of, NSYM = none */
static void spin(void)
{
	int r = rnd(6000), k = 0;
	uint8_t *m = s->me;
	purse.cash--;
	s->won = s->stake = s->fresh = 0;
	while (k < NSYM && r >= odds[k])
		r -= odds[k++];
	if (k < NSYM) {
		m[0] = m[1] = m[2] = k;
	} else if (r < CHERRY2) {
		m[0] = m[1] = m[2] = CHERRY;
		m[rnd(3)] = rnd(CHERRY);
		s->won = 1;
	} else {
		do
			for (int i = 0; i < 3; i++)
				m[i] = rnd(NSYM);
		while ((m[0] == m[1] && m[1] == m[2])
		       || (m[0] == CHERRY) + (m[1] == CHERRY) + (m[2] == CHERRY) > 1);
	}
	s->got = k;
	if (k == CASH)
		s->won = CASH_PAYS;
	else if (k == CHERRY)
		s->won = CHERRY_PAYS;
	else if (k < NTREASURES && count(k) == MOST)
		s->won = things[k].worth;
	else if (k < NTREASURES) {
		add(k, 1);
		s->fresh = 1;
	}
	earn(s->won);
	pet.fun = lim(pet.fun + 5, 0, 100);
	s->seed = rnd(NSYM);
	/* two the same: the third takes its time */
	s->bet = m[0] == m[1] ? 3000 : 2100;
	phase(1);
}

/* the reels have stopped, and what it won has been seen */
static int stopped(void)
{
	return uptime_ms() - s->t0 > s->bet + (s->won || s->fresh ? 1300 : 300);
}

static void slots(int t)
{
	struct look p = seated();
	int e = t - s->bet, win = s->won || s->fresh;

	if (!s->ph || stopped())
		keys(NEXT, DO);
	if (!s->ph) {
		if (!purse.cash) {
			play();
			return;
		}
		draw_pet(&p);
		if (s->stake == LEAVE) {
			text(18, 3, "Leave", L(14), 9);
		} else {
			dollars(16, 0, "Spin ", 1, L(14));
			dollars(16, 6, "of ", purse.cash, L(6));
		}
		if (idle(20000))
			sit();
		return;
	}
	p.lid = 0;
	if (e < 0) {
		p.lx = 1;
		p.small = s->bet > 2100 && t > 1500;	/* could it be ... */
	} else if (win) {
		p.mouth = 10;
		p.mood = p.glow = 16;
		p.droop = 0;
		p.base -= t / 200 & 1;
	} else {
		p.droop = lim(p.droop, 6, 16);
	}
	draw_pet(&p);
	if (win && e > 1300) {
		int v = t / 250 & 1 ? L(15) : L(9);
		if (s->got < NTREASURES) {
			icon(14, P(2), s->got, L(15));
			for (int i = 0; i < 4; i++)	/* it sparkles */
				px(12 + (i * 7 + t / 300 * 5) % 11, (i * 5 + t / 300 * 3) % H, L(12),
				   vis_sin((t % 300) * 128 / 300) * 2);
			text(24, 0, things[s->got].name, L(13), 9);
			char b[8] = "x";
			num(b + 1, count(s->got));
			if (s->fresh)	/* and how many that makes */
				text(24, 6, e / 1000 & 1 && count(s->got) > 1 ? b : "Won!", v, 9);
			else
				dollars(24, 6, "+", s->won, v);
		} else {
			dollars(20, 3, "+", s->won, v);
		}
		if (e > (s->got < NTREASURES ? 5500 : 3300))
			go(SLOTS), s->ph = 0;
		return;
	}
	for (int i = 0; i < 3; i++) {
		int left = lim((i < 2 ? 900 + 600 * i : s->bet) - t, 0, 9999), x = 14 + 10 * i;
		int off = (left < 400 ? left * left / 800 : left - 200) * 5 / 4;
		int lit = !win || e < 0 || !(s->got < NSYM || s->me[i] == CHERRY) || t / 160 & 1;
		for (int n = off / P(10); n <= off / P(10) + 1; n++)
			icon(x, P(2) - off + n * P(10), n ? (n * 3 + i * 5 + s->seed) % NSYM : s->me[i],
			     left > 400 ? L(9) : lit ? L(14) : L(7));
	}
	for (int i = 0; i < 4 * H; i++)		/* the frame; its lamps run when it wins */
		px(12 + i / H * 10, i % H, win && e > 0 && (i % H + t / 80) % 4 == 0 ? L(14) : L(2.5), 256);
	if (!win && e > 1500)
		go(SLOTS), s->ph = 0;
}

#define SPEED_PRICE	7
enum { MEAT, SPEED, MINE, SHOP_LEAVE = MINE + NTREASURES };	/* the shop's lines */
static int there(int i)
{
	return i < MINE || i == SHOP_LEAVE || count(i - MINE);
}

static void trade(void)
{
	uint32_t now = uptime_ms();
	if (now - s->t0 < 300)
		return;
	if (s->item == SHOP_LEAVE) {
		sit();
		return;
	}
	if (s->item == SPEED) {
		if (pet.energy >= 100)		/* it says so already */
			return;
		if (purse.cash >= SPEED_PRICE) {
			purse.cash -= SPEED_PRICE;
			s->meal = pet.energy;
			pet.energy = 100;
			go(RUSH);
			return;
		}
	} else if (s->item == MEAT) {
		if (purse.cash >= STEAK_PRICE) {
			purse.cash -= STEAK_PRICE;
			pet.fun = lim(pet.fun + 15, 0, 100);
			s->meal = STEAK;
			feed();
			return;
		}
	} else if (!s->sure || now - s->sure > 4000) {	/* it can't be bought back */
		s->sure = now;
		s->told = 0;
		return;
	} else {
		add(s->item - MINE, -1);
		earn(things[s->item - MINE].worth);
		if (!there(s->item))
			s->item = 0;
	}
	s->sure = 0;
	s->told = now;
}

static void shop(int t)		/* the pet waits outside: there's no room */
{
	int i = s->item - MINE;
	uint32_t now = uptime_ms();
	keys(NEXT, DO);
	if (idle(10000))
		sit();
	if (s->item == SHOP_LEAVE) {
		text(14, 3, "Leave", L(14), 9);
		return;
	}
	if (s->item == MEAT) {
		meat(P(10), P(5), 330);
	} else if (s->item == SPEED) {
		icon(8, P(2), BOLT, L(15));
	} else {
		char b[8] = "x";
		num(b + 1, count(i));
		icon(4, P(2), i, L(14));
		text(12, 3, b, L(9), 3);
	}
	if (s->told && now - s->told < 1300) {
		text(24, 0, "Cash", L(8), 9);
		dollars(24, 6, "", purse.cash, L(14));
	} else if (i < 0) {
		int fast = s->item == SPEED, price = fast ? SPEED_PRICE : STEAK_PRICE;
		int no = fast && pet.energy >= 100;
		text(24, 0, t / 1300 & 1 ? no ? "Full" : "Buy" : fast ? "Speed" : "Steak", L(12), 9);
		dollars(24, 6, "", price, purse.cash >= price && !no ? L(14) : L(4));
	} else {
		int sure = s->sure && now - s->sure <= 4000;
		text(24, 0, sure ? "Sure?" : t / 1300 & 1 ? "Sell" : things[i].name,
		     sure && t / 250 & 1 ? L(15) : L(12), 9);
		dollars(24, 6, "+", things[i].worth, L(14));
	}
}

static void rush(int t)		/* wide awake */
{
	struct look p = normal();
	int on = t > 500;
	p.cx = 8 + (on && t / 40 & 1);
	p.wide = lim(p.wide, 0, 32);
	p.lid = 0;
	p.lx = !on;
	p.ly = 0;
	if (on) {
		p.small = 1;
		p.mood = p.glow = 16;
		p.droop = 0;
		p.mouth = 10;
		p.base -= t / 110 & 1;
	}
	draw_pet(&p);
	if (!on)
		icon(38 - 26 * t / 500, P(2), BOLT, L(15));
	else
		text(21, 1, "Zoom!", t / 120 & 1 ? L(15) : L(8), 9);
	bar(8, s->meal + ((100 - s->meal) * ease(t, 600, 1700) >> 8), 100);
	if (t > 3300)
		sit();
}

/* ---- the loan shark */

/* the sea, h deep, from column x0; chop: how rough, 1/16 px */
static void water(uint32_t t, int x0, int h, int v, int chop)
{
	for (int x = x0; x < W; x++) {
		int y = P(11) - h - ((5 + chop) * wave(t + x * 143, 1634)
			+ (4 + chop) * wave(400000000 + x * 171 - t, 1194)) / 127;
		for (int j = lim(y >> 4, 0, H); j < H; j++) {
			int a = lim(j * 16 + 16 - y, 0, 16);
			px(x, j, v + (a < 16 ? L(2.5) : 0), a * 16);
		}
	}
}

/* up of 256; d: the way it swims: the slope goes first, the back is steep */
static void fin(int x, int up, int d)
{
	int top = P(9) - (P(4.8) * up >> 8);
	for (int y = lim(top >> 4, 0, H); y < H; y++) {
		int k = lim((y * 16 + 8 - top) * 256 / P(6.8), 0, 256);
		int back = -26 + vis_sin(k / 2) * 11 / 127, front = 3 + (P(6.6) * k >> 8) + vis_sin(k / 2) * 6 / 127;
		if (y * 16 + 8 >= top)
			span(y, d > 0 ? x + back : x - front, d > 0 ? x + front : x - back, L(11) - k / 5, 256);
	}
}

static void shark(int y, int talk, int tip)
{
	static const uint32_t skin[2][8] = { { 0x07FF0, 0x18FF8, 0x70FBC, 0xF8F7F, 0xFFEFF, 0x003FE, 0x007FC, 0x1FFFE },
		{ 0x07FF0, 0x18FF8, 0x70FBC, 0xF8F7F, 0x806FF, 0x003FE, 0x007FC, 0x1FFFE } };
	static const uint32_t teeth[2][8] = { { 0x00000, 0x00000, 0x06000, 0x00000, 0x00000, 0x55400, 0x15000, 0x00000 },
		{ 0x00000, 0x00000, 0x06000, 0x00000, 0x55000, 0x00000, 0x15000, 0x00000 } };
	static const uint32_t hat[] = { 0x01F80, 0x01F80, 0x07FE0 };
	for (int j = 0; j < 8; j++)	/* nothing shows through it */
		for (int x = 26; x < 42; x++)
			px(x, y + 3 + j, 0, 256);
	bits(24, y + 3, skin[talk], 8, 20, L(5.5));
	bits(24, y + 3, teeth[talk], 8, 20, L(15));
	bits(24 - 2 * tip, y - tip, hat, 2, 20, L(10));
	bits(24 - 2 * tip, y + 2 - tip, hat + 2, 1, 20, L(14));
}

static void note(int x, int y)		/* a banknote */
{
	for (int i = 0; i < 15; i++)
		px(x + i % 5, y + i / 5, i == 7 ? L(2) : L(12), 256);
}

static void answer(int a)	/* to the offer: 1 yes, 2 no */
{
	if (s->ph || uptime_ms() - s->t0 < 3000)
		return;
	if (a == 1) {
		purse.debt = DEBT;
		purse.due = LOAN_MIN;
		purse.warned = 0;
		s->fin = uptime_ms() + 60000;
		earn(LOAN);
	}
	phase(a);
}

static void ask(int t)		/* there's no money: it comes to help */
{
	struct look p = seated();
	int up = s->ph ? 256 - ease(t, s->ph == 1 ? 1700 : 300, s->ph == 1 ? 2300 : 900) : ease(t, 2200, 2800);
	int happy = s->ph == 1 && t > 600;
	if (!s->ph && t < 1000)
		text(26, 1, "$0", L(13), 2);
	if (!s->ph && t > 500 && t < 2400)
		fin(P(48) - (P(13) * ease(t, 500, 1900) >> 8), ramp(t, 500, 900) * (256 - ramp(t, 1950, 2300)) >> 8, -1);
	if (up)
		shark(11 - (11 * up >> 8), !s->ph && t > 3000 && t < 4600 && t / 170 & 1, 0);
	p.small = !s->ph && t > 2200 && t < 4000;
	if (happy) {
		p.mouth = 10;
		p.mood = p.glow = 16;
		p.droop = 0;
		p.base -= t / 200 & 1;
	}
	draw_pet(&p);
	water(t, 15, s->ph && t > (s->ph == 1 ? 2000 : 900) ? 0 : P(1.4) * ramp(t, 0, s->ph ? 1 : 600) >> 8, L(3.5), 0);
	if (!s->ph && t > 3000) {
		if (t < 4600 || (t - 4600) / 1800 & 1) {
			dollars(12, 0, "+", LOAN, t / 300 & 1 ? L(15) : L(11));
		} else {
			dollars(12, 0, "-", DEBT, L(13));
			text(13, 6, "3h", L(13), 3);
		}
		keys(NO, DO);
	}
	if (s->ph == 1 && t < 600)
		note(26 - 15 * t / 600, 6 - (vis_sin(t * 128 / 600) * 4 >> 7));
	if (s->ph ? t > (s->ph == 1 ? 2500 : 1100) : idle(25000)) {
		if (s->ph) {
			go(BET);
			s->stake = 0;
		} else {
			answer(2);
		}
	}
}

static void paid(int t)		/* a pleasure doing business */
{
	struct look p = seated();
	int up = ease(t, 0, 600) * (256 - ease(t, 4700, 5300)) >> 8, tip = t > 2900 && t < 4200;
	if (up)
		shark(11 - (11 * up >> 8), t > 2200 && t < 2700 && t / 130 & 1, tip);
	p.smile = t > 2900;
	draw_pet(&p);
	water(t, 15, P(1.4) * up >> 8, L(3.5), 0);
	for (int i = 0; i < 3; i++) {
		int k = t - 800 - 400 * i;
		if (k > 0 && k < 600)
			note(11 + 15 * k / 600, 7 - (vis_sin(k * 128 / 600) * 3 >> 7));
	}
	if (t > 5500)
		sit();
}

static void remind(int t)	/* it lets itself be seen */
{
	struct look p = normal();
	int x = P(52) - P(62) * (t - 400) / 4000, near = t > 400 && t < 4400;
	int before = x > P(10);
	p.cx = 9;
	p.ly = 0;
	p.wide = lim(p.wide, 0, 32);
	p.lx = near ? before ? 1 : -1 : 1;
	p.lid = 0;
	p.small = near;
	p.droop = lim(p.droop, near ? 7 : 0, 16);
	p.smile = 0;
	if (near && before)
		fin(x, 256, -1);
	draw_pet(&p);
	if (near && !before)
		fin(x, 256, -1);
	if (t < 4900)
		water(t, 0, P(1.7) * ramp(t, 0, 400) * (256 - ramp(t, 4400, 4900)) >> 16, L(3), 0);
	if (t > 4900) {
		char b[12];
		/* its time is up: half an hour more. If that happened just now, the
		 * shark comes again for it, so that it's on show long enough */
		if (!purse.due && !purse.warned && t < 5400) {
			purse.warned = 1;
			purse.due = LAST_MIN;
			dirty = 1;
		}
		dollars(17, 0, "Owe ", purse.debt, L(9));
		char *e = b;
		if (purse.due >= 60) {
			e = num(b, purse.due / 60);
			*e++ = 'h';
			*e++ = ' ';
		}
		strcpy(num(e, purse.due % 60), "m");
		text(17, 6, b, t / 300 & 1 ? L(15) : L(9), 12);
	}
	if (t > 9000) {
		s->fin = uptime_ms() + (purse.due > 60 ? 90000 : 40000);
		s->x = s->to = 9;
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

/* what's left of it, k ms after: the same every time, splashes that run down */
static void mess(int k)
{
	uint32_t q = 0x2545F491;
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
	mess(k);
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

/* straight up out of the sea; open: of 256 */
static void jaws(int cx, int top, int open)
{
	for (int y = lim(top >> 4, 0, H); y < H; y++) {
		int k = lim((y * 16 + 8 - top) * 256 / P(11), 0, 256);
		int in = (256 - lim(k * 21 / 20, 0, 256)) * open / 410;
		int out = P(2) + (open * (256 - k * 9 / 20) / 410) + lim(k * 8 / 5, 0, 256) * (88 - open / 12) / 256;
		int v = L(7) + lim(P(8) - y * 16, 0, 128) * 5 / 16;
		if (y * 16 + 8 < top)
			continue;
		span(y, cx - out, cx - in, v, 256);
		span(y, cx + in, cx + out, v - L(1.5), 256);
	}
	for (int i = 0; i < 4; i++) {	/* teeth */
		int y = top + 10 + 32 * i, k = (y - top) * 256 / P(11);
		int in = (256 - lim(k * 21 / 20, 0, 256)) * open / 410 - (open > 40 ? 8 : 0);
		if (y < 0 || y >= P(9.5))
			continue;
		px((cx - in) >> 4, y >> 4, L(15), 256);
		px((cx + in) >> 4, y >> 4, L(15), 256);
	}
}

static int collect(int t)	/* it hasn't been paid */
{
	int cx = P(20.5);
	if (t < 4080) {
		struct look p = normal();
		int x = P(52) - (P(34) * ramp(t, 500, 2600) >> 8);
		if (t < 2700)
			fin(x, ramp(t, 400, 700) * (256 - ease(t, 2300, 2650)) >> 8, -1);
		p.cx = 20 + (t > 1300 && t < 2600 && t / 50 & 1);
		p.wide = p.lid = p.smile = 0;
		p.lx = t < 2500;
		p.ly = t > 2500 && t < 3500;
		p.small = t > 1800;
		p.droop = 9;
		p.glow = 5;
		p.mouth = t > 3500 ? 16 : 0;
		draw_pet(&p);
		if (t > 900 && t < 3500)
			sweat(25, t);
		if (t > 3500)
			jaws(cx, P(11) - (P(12) * ease(t, 3500, 3800) >> 8), 256 - ease(t, 3900, 4010));
		int rough = ramp(t, 3450, 3650);
		water(t, 0, P(1.8) + (P(1.2) * rough >> 8), L(3), rough / 16);
		return 0;
	}
	int k = t - 4080;
	if (k < 90) {
		memset(s->cv, L(15), sizeof(s->cv));
		return 0;
	}
	if (k < 2400) {
		mess(k);
		dim(256 - ramp(k, 1300, 2300));
	}
	if (k < 1550)			/* it shakes what it has, and sinks */
		jaws(cx + wave(k, 239) * 35 / 127, P(13) * ease(k, 650, 1550) / 256 - P(1),
		     k < 350 || k / 140 & 1 ? 0 : 56);
	/* the eye comes up, and has a look round */
	int ex = P(27.5), ey = P(12) - (P(4.6) * ease(k, 2100, 2600) >> 8) + wave(t, 1634) * 7 / 127;
	if (k < 5250) {
		if (k > 3300)
			fin(P(27) * ramp(k, 3300, 5000) / 256 - P(8), ease(k, 3300, 3600) * (256 - ease(k, 4850, 5000)) >> 8, 1);
		if (k > 2100)
			eyeball(ex, ey, P(2.3), k < 2700 ? 64 : k < 3000 ? 0 : 128, k > 3700);
	}
	if (k > 4950 && k < 5700)
		jaws(ex, P(11) - vis_sin((k - 4950) * 128 / 750) * P(9.5) / 127, lim(140 - (k - 4950) / 2, 0, 140));
	if (k > 6250 && k < 6900) {	/* excuse me */
		int u = (k - 6250) * 256 / 650;
		disc(ex, P(9) - (P(7) * u >> 8), 16 + u / 11, 16 + u / 11, L(8), 256 - u);
		disc(ex, P(9) - (P(7) * u >> 8), 5 + u / 16, 5 + u / 16, 0, 256);
	}
	int rough = 21 - (21 * ramp(k, 600, 2100) >> 8);
	if (k > 4900 && k < 5700)
		rough += 10;
	water(t, 0, P(1.9), L(3) + (L(3) * (256 - ramp(k, 1500, 4500)) >> 8), rough);
	dim(256 - ramp(k, 6850, 7150));
	return k > 7150;
}

static void grave(int t)
{
	static const char *const why[] = { "Burst", "Starved", "Eaten", "Settled" };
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
		text(16, 6, days(b, pet.age / 1440), L(8), n - strlen(why[pet.cause]));
	}
}

/* ---------------------------------------------------------------- the backup */

/* ng misc 21, first byte the step, answered with one report
 *   'P' 'E' 'T' step status(int8) there(0/1) n 0, then the pet, 32 bytes, and
 *   its money, n bytes (12; v80 had none)
 *  0 read
 *  1 set    a pet as read, with its money or without: then it gets the $10 a
 *           new one has. status -1 = it's damaged, -4 = the last one is still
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
	struct purse m;
	memset(&p, 0, sizeof(p));
	new_purse(&m);
	if (!loaded) {
		st = -8;		/* still starting up */
	} else if (in_wait) {
		st = -4;
	} else if (val[0] == 1) {
		if (len < 1 + sizeof(p)) {
			st = -2;
		} else {
			memcpy(&p, val + 1, sizeof(p));
			if (len >= 1 + sizeof(p) + sizeof(m))
				memcpy(&m, val + 1 + sizeof(p), sizeof(m));
			else
				m.check = purse_check(&m);
			if (!pet_valid(&p) || !purse_valid(&m) || p.seen > DEAD || p.dirt > 4 || p.fun > 100
			    || p.energy > 100 || p.last >= 60 * 1440) {
				st = -1;
			} else {
				in.pet = p;
				in.purse = m;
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
		m = purse;
		m.check = purse_check(&m);
	}
	uint8_t r[64] = { 'P', 'E', 'T', val[0], (uint8_t)st, p.magic == MAGIC, sizeof(m) };
	if (r[5]) {
		memcpy(r + 8, &p, sizeof(p));
		memcpy(r + 8 + sizeof(p), &m, sizeof(m));
	}
	ng_send_reply(r, sizeof(r));
	return st;
}

void pet_take(void)
{
	if (!in_wait)
		return;
	uint32_t now = clock_min();
	pet = in.pet;
	purse = in.purse;
	pet.last = now ? now - in.pet.last : 0;
	up_ms = uptime_ms();
	fresh = dirty = 1;
	in_wait = 0;
	pet_save();
}

/* ----------------------------------------------------------- what demos.c calls */

void pet_wait(void)
{
	static uint32_t at;
	uint32_t now = uptime_ms();
	if (now - at < 500) {
		s->t0 += now - at;
		s->key += now - at;
	}
	at = now;
}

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
	s->fin = uptime_ms() + 15000;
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
	s->top = 0;

	/* something new that nobody has seen yet, once it's not busy */
	if (s->scene == HOME && pet.stage == DEAD)
		go(pet.seen == DEAD ? GRAVE : DIE), t = 0;
	else if (s->scene == HOME && pet.stage > BABY && pet.seen < pet.stage)
		go(GROW), t = 0;
	else if ((s->scene == HOME || s->scene == BET || (s->scene == SLOTS && !s->ph)) && purse.debt && ((!purse.due && !purse.warned)
		 || (s->scene == HOME && !s->menu && !s->stats && !asleep && uptime_ms() >= s->fin)))
		go(REMIND), t = 0;

	int room = s->scene == BET || s->scene == HAND || s->scene == SLOTS || s->scene == SHOP;
	switch (s->scene) {
	case HATCH:	hatch(t); break;
	case GROW:	grow(t); break;
	case EAT:	eat(t); break;
	case CLEAN:	clean(t); break;
	case BET:	bet(t); break;
	case HAND:	hand(t); break;
	case SHOP:	shop(t); break;
	case SLOTS:	slots(t); break;
	case RUSH:	rush(t); break;
	case TICKLED:	tickled(t); break;
	case ASK:	ask(t); break;
	case PAID:	paid(t); break;
	case REMIND:	remind(t); break;
	case GRAVE:	grave(t); break;
	case DIE:
		if (pet.cause == BURST ? burst(t) : pet.cause == STARVED ? starve(t)
		    : pet.cause == EATEN ? eaten(t) : collect(t)) {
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
	draw_keys(room || (s->scene == HOME && s->menu));
	/* it blanks the LEDs for a moment: not in the middle of something. But the
	 * bet is saved while there are no cards yet: switching off doesn't undo it */
	if (s->scene == HOME || s->scene == GRAVE || s->scene == BET || s->scene == SLOTS
	    || (s->scene == HAND && s->ph == DEALING))
		pet_save();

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
	rng ^= now << 8;	/* nobody knows when that is */
	if (!rng)
		rng = 1;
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
	if (s->scene == REMIND && purse.due) {	/* seen it; but not the last time */
		if (purse.warned && now - s->t0 < 7000)
			return 1;
		go(HOME);
	}
	s->key = now;
	return pet.stage == DEAD || (s->scene != HOME && s->scene != BET && s->scene != HAND
		&& s->scene != SHOP && s->scene != ASK && s->scene != SLOTS);
}

void pet_pick(void)
{
	if (other_press())
		return;
	switch (s->scene) {
	case BET:
		do
			s->stake = (s->stake + 1) % (LEAVE + 1);
		while (s->stake && s->stake != LEAVE	/* the same bet once */
		       && (stake() <= 1 || (s->stake == 1 ? purse.cash < 5 : purse.cash == 5)));
		return;
	case HAND:
		hit();
		return;
	case SHOP:
		do
			s->item = (s->item + 1) % (SHOP_LEAVE + 1);
		while (!there(s->item));
		s->told = s->sure = 0;
		return;
	case SLOTS:
		if (!s->ph)
			s->stake = s->stake ? 0 : LEAVE;
		else if (stopped())
			go(SLOTS), s->ph = 0;
		return;
	case ASK:
		answer(2);
		return;
	}
	if (s->menu) {
		s->sel = (s->sel + 1) % nlines();
	} else {		/* what it needs most comes first */
		s->sel = purse.warned && purse.debt && purse.cash >= purse.debt ? PAY
			: asleep ? REST : pet.dirt > 2 ? MOP
			: pet.food <= pet.fun && pet.food < 80 ? purse.cash ? FEED : PLAY	/* to win some */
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
	switch (s->scene) {
	case BET:
		if (s->stake == LEAVE)
			sit();
		else
			deal();
		return;
	case HAND:
		stand();
		return;
	case SHOP:
		trade();
		return;
	case SLOTS:
		if (!s->ph && s->stake == LEAVE)
			sit();
		else if (!s->ph || stopped()) {
			if (purse.cash)
				spin();
			else
				s->ph = 0;
		}
		return;
	case ASK:
		answer(1);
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
		if (!purse.cash) {	/* the menu stays, and says why */
			s->menu = 1;
			break;
		}
		purse.cash--;
		s->meal = MEAL;
		feed();
		break;
	case PLAY:
		play();
		break;
	case REELS:
		s->ph = s->stake = 0;
		go(SLOTS);
		break;
	case MOP:
		go(CLEAN);
		break;
	case TICKLE:
		go(TICKLED);
		break;
	case SHOPS:
		go(SHOP);
		s->item = s->sure = 0;
		s->told = s->t0;
		break;
	case PAY:
		purse.cash -= purse.debt;
		purse.debt = purse.warned = purse.due = 0;
		go(PAID);
		break;
	default:
		if (!was) {
			asleep = pet.bed = 1;
			pet.up = 0;
		}
		go(HOME);
	}
}
