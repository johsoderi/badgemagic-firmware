/* Plays a clock's script, see script.h. No hardware in here: the tests run it on a
 * computer, against the web app's preview (scriptEval() and scriptDraw() there). */
#include "script.h"
#include <string.h>

#define W 44
#define H 11
#define TL_HDR 11
#define EV_HDR 22

static int rd16(const uint8_t *p)
{
	return p[0] | p[1] << 8;
}

static int32_t rd32(const uint8_t *p)
{
	return (int32_t)(p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24);
}

/* after the clock's slots and digits */
static const uint8_t *levels_at(const uint8_t *e)
{
	return e + 8 + (e[3] ? e[3] * 3 + e[6] * e[4] * 2 : 0);
}

static const uint8_t *sprites_at(const uint8_t *e)
{
	const uint8_t *p = levels_at(e);
	return p + 1 + p[0] + 2;
}

static const uint8_t *chars_at(const uint8_t *e)
{
	const uint8_t *p = sprites_at(e);
	return p + 1 + p[0] * 4;
}

static int tl_len(const uint8_t *tl)
{
	return TL_HDR + rd16(tl + 9);
}

/* ---------------------------------------------------------------- the check */

/* a timeline of at most n bytes: its length, or -1 */
static int tl_check(const uint8_t *tl, int n, int nspr)
{
	if (n < TL_HDR || n < tl_len(tl))
		return -1;
	int32_t from = rd32(tl), to = rd32(tl + 4);
	if (from > to || from <= -SCR_DAY || to > SCR_DAY)
		return -1;
	const uint8_t *p = tl + TL_HDR, *end = tl + tl_len(tl);
	for (int i = 0; i < tl[8]; i++) {
		if (end - p < 6 || end - p < 6 + p[5])
			return -1;
		int32_t at = rd32(p);
		int k = p[5];
		const uint8_t *a = p + 6;
		if (at <= -SCR_DAY || at > SCR_DAY)
			return -1;
		switch (p[4]) {
		case SCR_SHOW:
			if (k < 4 || !rd16(a))
				return -1;
			for (int j = 3; j < k; j++)
				if (a[j] >= nspr)
					return -1;
			break;
		case SCR_MOVE:
			if (k != 6 || a[1] > SCR_HOP)
				return -1;
			break;
		case SCR_FLIP:
			if (k != 1)
				return -1;
			break;
		case SCR_HIDE:
			if (k != 2)
				return -1;
			break;
		default:
			return -1;
		}
		p += 6 + k;
	}
	return p == end ? tl_len(tl) : -1;
}

static int ev_check(const uint8_t *ev, int n, int nspr)
{
	if (n < EV_HDR || n < 6 + rd16(ev + 4) || rd16(ev + 4) < EV_HDR - 6)
		return -1;
	int32_t period = rd32(ev + 6), phase = rd32(ev + 10), a = rd32(ev + 14), b = rd32(ev + 18);
	if (ev[0] > 1 || !ev[2] || period < 1 || period > SCR_DAY || phase < 0 || phase >= SCR_DAY
	    || a <= -SCR_DAY || a > b || b > SCR_DAY)
		return -1;
	const uint8_t *p = ev + EV_HDR, *end = ev + 6 + rd16(ev + 4);
	for (int i = 0; i < ev[2]; i++) {
		int k = tl_check(p, end - p, nspr);
		if (k < 0)
			return -1;
		p += k;
	}
	return p == end ? 6 + rd16(ev + 4) : -1;
}

int script_check(const uint8_t *e, int n)
{
	const uint8_t *end = e + n, *p;
	if (n < 8 || e[0] != 2 || e[7] > 3)
		return 0;
	if (e[3]) {
		if (e[3] > 6 || !e[4] || !e[5] || e[5] > 16 || e[6] < 11)
			return 0;
		if (levels_at(e) > end)
			return 0;
		for (int i = 0; i < e[3]; i++)
			if (e[8 + i * 3 + 2] > 5)
				return 0;
	}
	p = levels_at(e);
	if (end - p < 1 || end - p < 1 + p[0] + 3)
		return 0;
	p = sprites_at(e);
	int nspr = p[0];
	if (end - p < 1 + nspr * 4 + 1)
		return 0;
	for (int i = 0; i < nspr; i++) {
		const uint8_t *q = p + 1 + i * 4;
		if (rd16(q) + (q[2] * q[3] + 1) / 2 > n)
			return 0;
	}
	p = chars_at(e);
	int nch = *p++;
	if (nch > SCR_CHARS)
		return 0;
	for (; nch; nch--) {
		if (end - p < 5 || end - p < 5 + rd16(p + 3))
			return 0;
		const uint8_t *q = p + 5, *stop = q + rd16(p + 3);
		int k = tl_check(q, stop - q, nspr);
		if (k < 0 || rd32(q + 4) < 0 || stop - q < k + 1)
			return 0;
		q += k;
		int nev = *q++;
		for (; nev; nev--) {
			k = ev_check(q, stop - q, nspr);
			if (k < 0)
				return 0;
			q += k;
		}
		if (q != stop)
			return 0;
		p = stop;
	}
	return 1;
}

int script_has_press(const uint8_t *e)
{
	const uint8_t *p = chars_at(e);
	for (int n = *p++; n; n--) {
		const uint8_t *q = p + 5;
		q += tl_len(q);
		for (int k = *q++; k; k--, q += 6 + rd16(q + 4))
			if (q[0] == 1)
				return 1;
		p += 5 + rd16(p + 3);
	}
	return 0;
}

/* ----------------------------------------------------------------- the time */

/* how far of d a move has come, u ms into its len, to the nearest pixel */
static int moved(int d, int shape, uint32_t u, uint32_t len)
{
	if (u >= len)
		return shape == SCR_HOP ? 0 : d;
	uint64_t a = d < 0 ? -d : d, den = (uint64_t)len * len, num;
	switch (shape) {
	case SCR_UP:	/* slower and slower, like something thrown */
		num = a * u * (2 * len - u);
		break;
	case SCR_DOWN:	/* faster and faster */
		num = a * u * u;
		break;
	case SCR_HOP:
		num = 4 * a * u * (len - u);
		break;
	default:
		num = a * u * len;
	}
	int r = (int)((2 * num + den) / (2 * den));
	return d < 0 ? -r : r;
}

static void play(const uint8_t *tl, int32_t t, int c, struct scene *s)
{
	const uint8_t *p = tl + TL_HDR;
	for (int i = tl[8]; i; i--, p += 6 + p[5]) {
		int32_t u = t - rd32(p);
		const uint8_t *a = p + 6;
		if (u < 0)
			break;		/* they are in order */
		switch (p[4]) {
		case SCR_SHOW: {
			int n = p[5] - 3, k = u / rd16(a);
			s->ch[c].spr = a[3 + ((a[2] & 1) && k >= n ? n - 1 : k % n)];
			break;
		}
		case SCR_MOVE: {
			int dx = moved((int8_t)a[2], a[1], u, rd16(a + 4));
			int dy = moved((int8_t)a[3], a[1], u, rd16(a + 4));
			if (a[0]) {
				s->clock_x += dx;
				s->clock_y += dy;
			} else {
				s->ch[c].x += dx;
				s->ch[c].y += dy;
			}
			break;
		}
		case SCR_FLIP:
			s->ch[c].flip = a[0];
			break;
		case SCR_HIDE:
			if (a[0])
				s->clock_hide = a[1];
			else
				s->ch[c].hide = a[1];
			break;
		}
	}
}

/* the same for one occurrence of an event for as long as it lasts */
static uint32_t dice(int32_t day, int32_t at, int id, int salt)
{
	uint32_t h = (uint32_t)day * 73856093u ^ (uint32_t)at * 19349663u
		     ^ (uint32_t)(id * 4 + salt) * 83492791u;
	h ^= h >> 13;
	h *= 0x5bd1e995u;
	h ^= h >> 15;
	h *= 0x2c1b3c6du;
	return h ^ h >> 12;
}

/* the timeline of the event that is on now, and the time in it; or NULL */
static const uint8_t *event_now(const uint8_t *ev, int32_t ms, int32_t day, int32_t press, int32_t *t)
{
	int32_t period = rd32(ev + 6), a = rd32(ev + 14), b = rd32(ev + 18), at;
	if (ev[0] == 1) {
		if (press < 0)
			return NULL;
		*t = press;
		at = (ms - press + SCR_DAY) % SCR_DAY;
		day = 0;
	} else {
		int32_t now = ms - rd32(ev + 10), last = (SCR_DAY - 1) / period * period;
		if (now < 0) {		/* the day starts at the event's own time */
			now += SCR_DAY;
			day--;
		}
		if (now - SCR_DAY >= a) {	/* on its way to the next day's first */
			at = 0;
			*t = now - SCR_DAY;
			day++;
		} else if (now >= a) {
			at = (now - a) / period * period;
			if (at > last)
				at = last;
			*t = now - at;
		} else {		/* the end of yesterday's last */
			at = last;
			*t = now - last + SCR_DAY;
			day--;
		}
	}
	if (*t < a || *t >= b || dice(day, at, ev[3], 1) % 100 >= ev[1])
		return NULL;
	const uint8_t *tl = ev + EV_HDR;
	for (int k = ev[2] > 1 ? dice(day, at, ev[3], 2) % ev[2] : 0; k; k--)
		tl += tl_len(tl);
	return *t >= rd32(tl) && *t < rd32(tl + 4) ? tl : NULL;
}

int script_eval(const uint8_t *e, int32_t ms, int32_t day, int32_t press, struct scene *s)
{
	const uint8_t *p = chars_at(e);
	int on = 0;
	memset(s, 0, sizeof(*s));
	s->n = *p++;
	for (int c = 0; c < s->n; c++) {
		const uint8_t *q = p + 5;
		int32_t loop = rd32(q + 4), t;
		s->ch[c].spr = -1;
		s->ch[c].x = (int8_t)p[0];
		s->ch[c].y = (int8_t)p[1];
		s->ch[c].flip = 0;
		play(q, loop ? ms % loop : ms, c, s);
		q += tl_len(q);
		for (int k = *q++; k; k--, q += 6 + rd16(q + 4)) {
			const uint8_t *tl = event_now(q, ms, day, press, &t);
			if (tl) {
				play(tl, t, c, s);
				on |= q[0] ? 2 : 1;
				break;
			}
		}
		s->ch[c].flip ^= p[2] & 1;
		p += 5 + rd16(p + 3);
	}
	return on;
}

/* -------------------------------------------------------------- the picture */

/* a pixel of the stage, which stands upright however the badge is held */
static void put(uint8_t *lv, int rot, int x, int y, uint8_t l)
{
	int bx, by;
	switch (rot) {
	case 0: bx = x; by = y; break;
	case 1: bx = W - 1 - y; by = x; break;
	case 2: bx = W - 1 - x; by = H - 1 - y; break;
	default: bx = y; by = H - 1 - x;
	}
	if (bx >= 0 && bx < W && by >= 0 && by < H)
		lv[by * W + bx] = l;
}

void script_draw(const uint8_t *e, const struct scene *s, const uint8_t *digit, uint8_t *lv)
{
	int rot = e[7], cw = rot & 1 ? H : W, ch = rot & 1 ? W : H;
	const uint8_t *lev = levels_at(e), *spr = sprites_at(e);
	int ground = lev[1 + lev[0]];

	memset(lv, e[1], W * H);
	if (e[3] && !s->clock_hide) {
		/* the digits are kept turned: turn the move instead */
		int x = s->clock_x, y = -s->clock_y;
		int dx = rot == 0 ? x : rot == 1 ? -y : rot == 2 ? -x : y;
		int dy = rot == 0 ? y : rot == 1 ? x : rot == 2 ? -y : -x;
		int gw = e[4], gh = e[5];
		for (int i = 0; i < e[3]; i++) {
			const uint8_t *sl = e + 8 + i * 3;
			const uint8_t *g = e + 8 + e[3] * 3 + digit[sl[2]] * gw * 2;
			for (int c = 0; c < gw; c++)
				for (int r = 0; r < gh; r++) {
					int bx = sl[0] + c + dx, by = sl[1] + r + dy;
					if (rd16(g + 2 * c) >> r & 1 && bx >= 0 && bx < W && by >= 0 && by < H)
						lv[by * W + bx] = e[2];
				}
		}
	}
	if (ground)
		for (int x = 0; x < cw; x++)
			put(lv, rot, x, ch - ground, lev[2 + lev[0]]);
	for (int c = 0; c < s->n; c++) {
		if (s->ch[c].spr < 0 || s->ch[c].hide)
			continue;
		const uint8_t *q = spr + 1 + s->ch[c].spr * 4, *px = e + rd16(q);
		int w = q[2], h = q[3];
		/* centred; an odd pixel puts it one to the right */
		int x0 = -((w - cw) >> 1) + s->ch[c].x, top = ch - ground - h - s->ch[c].y;
		for (int i = 0; i < w * h; i++) {
			int v = px[i >> 1] >> (i & 1 ? 0 : 4) & 15, x = i % w;
			if (v && v <= lev[0])
				put(lv, rot, x0 + (s->ch[c].flip ? w - 1 - x : x), top + i / w, lev[v]);
		}
	}
}
