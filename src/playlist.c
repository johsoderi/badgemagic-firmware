/* The playlist.
 *
 * ng misc 20, first byte the step, answered with one report
 *   'P' 'L' 'L' step status(int8) playing secs(u16) n, then the n ids
 *  0 read
 *  1 set    secs u16 (3 to 3600), n u8 (up to 50), n clip ids: see step 4 of
 *           misc 13; 0 is the built-in clock, one may be there more than once.
 *           None: everything in My Clips, then My Clocks. Kept over power-off
 *  2 play   from the first one. status -4 = not now (a game, a stream)
 *
 * Kept in the last EEPROM page, below the game's highscore.
 */
#include "playlist.h"
#include "userclip.h"
#include "data.h"
#include "ngctrl.h"
#include "ISP583.h"
#include <string.h>

#define MAGIC		0x50	/* 'P' */
#define SECS_DEFAULT	30
#define SECS_MIN	3
#define SECS_MAX	3600

static struct {
	uint8_t magic, n;
	uint16_t secs;
	uint8_t ids[PLAYLIST_MAX];
	uint8_t no_builtin;	/* 1: the built-in clock was removed */
	uint8_t check;
} list __attribute__((aligned(4)));
_Static_assert(sizeof(list) <= HIGHSCORE_EEPROM_OFFSET - LAST_PAGE_OFFSET, "last page");

volatile uint8_t playlist_on;
static int pos, now = -1;	/* the one on show: its place, and its id */

static uint8_t list_check(void)
{
	const uint8_t *b = (const uint8_t *)&list;
	uint8_t c = 0xC3;
	for (unsigned i = 0; i < sizeof(list) - 1; i++)
		c = (uint8_t)((c << 1 | c >> 7) ^ b[i]);
	return c;
}

void playlist_load(void)
{
	EEPROM_READ(LAST_PAGE_OFFSET, &list, sizeof(list));
	if (list.magic == MAGIC && list.check == list_check() && list.n <= PLAYLIST_MAX
	    && list.secs >= SECS_MIN && list.secs <= SECS_MAX)
		return;
	memset(&list, 0, sizeof(list));
	list.magic = MAGIC;
	list.secs = SECS_DEFAULT;
}

void playlist_save(void)
{
	list.check = list_check();
	data_last_page_write(LAST_PAGE_OFFSET, &list, sizeof(list));
}

int playlist_secs(void)
{
	return list.secs;
}

static int total(void)
{
	int n = list.n;
	return n ? n : uclips_count(CLIP_KIND_CLIP) + uclips_count(CLIP_KIND_CLOCK);
}

/* the id at a place, -1: nothing there */
static int id_at(int i)
{
	if (list.n)
		return i < list.n && uclip_by_id(list.ids[i]) ? list.ids[i] : -1;
	int clips = uclips_count(CLIP_KIND_CLIP);
	const struct uclip_hdr *h = i < clips ? uclip_nth(CLIP_KIND_CLIP, i)
		: uclip_nth(CLIP_KIND_CLOCK, i - clips);
	/* the built-in clock's header doesn't have to say its id */
	return !h ? -1 : h == uclip_by_id(0) ? 0 : h->id;
}

int builtin_clock_on(void)
{
	return !list.no_builtin;
}

void builtin_clock_set(int on)
{
	list.no_builtin = !on;
	playlist_save_later();
}

void playlist_rewind(void)
{
	pos = 0;
	now = -1;
}

int playlist_next(void)
{
	int n = total();
	/* when it's gone, the one after it has moved up into its place */
	int from = now >= 0 && id_at(pos) == now ? pos + 1 : pos;
	for (int k = 0; k < n; k++) {
		int i = (from + k) % n, id = id_at(i);
		if (id >= 0) {
			pos = i;
			return now = id;
		}
	}
	return now = -1;
}

void playlist_forget(int id)
{
	int n = 0, had = list.n;
	for (int i = 0; i < had; i++)
		if (list.ids[i] != id)
			list.ids[n++] = list.ids[i];
	if (n == had)
		return;
	list.n = n;
	memset(list.ids + n, 0, had - n);
	playlist_save_later();
}

uint8_t playlist_cmd(uint8_t *val, uint16_t len)
{
	if (len < 1)
		return -2;
	int8_t st = 0;
	const uint8_t *v = val + 1;
	len--;
	if (list.magic != MAGIC) {
		st = -8;		/* still starting up */
	} else if (val[0] == 1) {
		uint16_t secs = len >= 3 ? v[0] | v[1] << 8 : 0;
		int n = len >= 3 ? v[2] : 0;
		if (len < 3 || len < 3 + n) {
			st = -2;
		} else if (secs < SECS_MIN || secs > SECS_MAX || n > PLAYLIST_MAX) {
			st = -1;
		} else {
			list.n = 0;	/* the task may be looking */
			memset(list.ids, 0, sizeof(list.ids));
			memcpy(list.ids, v + 3, n);
			list.secs = secs;
			list.n = n;
			playlist_save_later();
		}
	} else if (val[0] == 2) {
		st = playlist_play_request();
	} else if (val[0]) {
		st = -1;
	}
	uint8_t r[64] = { 'P', 'L', 'L', val[0], (uint8_t)st, playlist_on,
			  list.secs & 0xff, list.secs >> 8, list.n };
	memcpy(r + 9, list.ids, list.n);
	ng_send_reply(r, sizeof(r));
	return st;
}
