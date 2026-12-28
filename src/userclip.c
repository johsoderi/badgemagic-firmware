/* The clip library.
 *
 * ng misc 13, first byte the step, every step answered with one report
 *   'U' 'C' 'L' step status(int8)  [+ data]
 *  0 begin   len u32, frames u16, ms u16, name (up to 11 bytes, 0-padded to 12),
 *            extra u16, src u16, kind u8: see struct uclip_hdr. All after ms
 *            may be left out. One of the same kind with the same
 *            name is replaced: gone from here on, its id kept
 *            -6 = no room, nothing changed; -7 = there is room but not in one
 *            piece: do step 6, then begin again
 *  1 data    offset u32, then up to 128 bytes (a multiple of 4, at a multiple of 4)
 *            each 4 KB block is erased the first time it is written to
 *  2 end     crc u32 (CRC-32 of all the data): checked against the flash,
 *            and only then is the header written - a half-done upload never
 *            shows up in the menu
 *  3 delete  id u8; without: the newest clip. The built-in clock (id 0) stays in
 *            the firmware, but is gone from the lists until step 8
 *  4 info    n u8: replies with the header (36 bytes) of the nth in My
 *            Clips, 0x80 + n: in My Clocks (0x80: the built-in one, id 0);
 *            without: of the newest clip.
 *            status 1 = none; for 0x80 with the header all the same: it's removed.
 *            The uploaded ones start at 0x81 either way
 *  5 space   replies version (5; 4: the built-in clock can't be removed; 3: no scripts (script.h); before: one uploaded clock at most, the JumpyClock;
 *            1: no quarter turns in kind), blocks, free blocks, the longest free run,
 *            clips, uploaded clocks, 1 while tidying
 *  6 tidy    moves the clips together, so the free blocks are in one piece.
 *            Goes on by itself; step 5 tells when it's done
 *  7 read    id u8, off u32, n u8 (up to 56): bytes of its data; the built-in
 *            clock's when it's removed, too: new ones start from it
 *  8 back    the built-in clock, after it was removed
 * -8 = tidying, or still starting up: ask again later
 *
 * Runs in the USB interrupt, except the tidying (its own task). Each flash
 * operation pauses the LEDs (an erase takes a few ms with interrupts off; the
 * LED tick would leave a column lit all that time) and is done with
 * interrupts off.
 */
#include "userclip.h"
#include "playlist.h"
#include "leddrv.h"
#include "ngctrl.h"
#include "CH58x_common.h"
#include "CH58xBLE_LIB.h"
#include <string.h>
#include "jumpy_default.h"

#define MAGIC 0x324C4355	/* "UCL2" */
#define HDR   ((int)sizeof(struct uclip_hdr))

struct entry { uint8_t blk, n; };	/* first block, blocks */
static struct entry dir[UCLIP_BLOCKS];	/* by id: the menu's order */
static volatile uint8_t dir_n;
volatile uint8_t uclip_gen;

static int up_active;			/* the upload going on */
static struct uclip_hdr up;
static uint8_t up_blk;
static uint8_t erased[UCLIP_BLOCKS / 8];	/* its blocks erased so far */
/* the clip a begin removed before it answered -7: its id waits for the retry */
static uint8_t keep_id, keep_kind;
static char keep_name[12];

#define EVT_MOVE 1
static tmosTaskID uclip_taskid = INVALID_TASK_ID;
static volatile uint8_t moving;
static uint8_t mv_from, mv_to, mv_n, mv_i;	/* mv_n 0: between clips */

uint32_t flash_wbuf[32];		/* 128 bytes a step, aligned for FLASH_ROM_WRITE;
					 * textstore.c shares it */
#define wbuf flash_wbuf

static uintptr_t blk_addr(int blk)
{
	return UCLIP_ADDR + blk * UCLIP_BLOCK;
}

static int blocks_for(uint32_t len)
{
	return (len + HDR + UCLIP_BLOCK - 1) / UCLIP_BLOCK;
}

/* over the header's bytes before the check itself */
static uint16_t hdr_check(const struct uclip_hdr *h)
{
	const uint8_t *p = (const uint8_t *)h;
	uint16_t c = 0x5A5A;
	for (int i = 0; i < HDR - 2; i++)
		c = c * 31 + p[i];
	return c;
}

static int hdr_ok(const struct uclip_hdr *h, int blk)
{
	return h->magic == MAGIC && h->check == hdr_check(h)
		&& h->len && h->len <= UCLIP_MAX
		&& blk + blocks_for(h->len) <= UCLIP_BLOCKS
		&& h->frames && h->ms >= 10 && h->ms <= 2000 && h->id
		&& (uint32_t)h->extra + h->src < h->len;
}

static int flash_erase_block(int blk)
{
	uint32_t irq;
	leds_pause();
	SYS_DisableAllIrq(&irq);
	int r = FLASH_ROM_ERASE(blk_addr(blk), UCLIP_BLOCK);
	SYS_RecoverIrq(irq);
	leds_resume();
	return r;
}

static int flash_write(uintptr_t addr, const void *src, int n)
{
	uint32_t irq;
	leds_pause();
	SYS_DisableAllIrq(&irq);
	memcpy(wbuf, src, n);	/* in here: the USB interrupt uses wbuf too */
	int r = FLASH_ROM_WRITE(addr, wbuf, n);
	SYS_RecoverIrq(irq);
	leds_resume();
	return r;
}

static const struct uclip_hdr *entry_hdr(const struct entry *e)
{
	return (const struct uclip_hdr *)blk_addr(e->blk);
}

static struct entry *entry_by_id(int id)
{
	for (int i = 0; i < dir_n; i++)
		if (entry_hdr(&dir[i])->id == id)
			return &dir[i];
	return NULL;
}

static void dir_remove(struct entry *e)
{
	int i = e - dir;
	dir_n--;
	for (; i < dir_n; i++)
		dir[i] = dir[i + 1];
	uclip_gen++;
}

static void dir_add(int blk)
{
	const struct uclip_hdr *h = (const struct uclip_hdr *)blk_addr(blk);
	int i = dir_n;
	for (; i > 0 && entry_hdr(&dir[i - 1])->id > h->id; i--)
		dir[i] = dir[i - 1];
	dir[i] = (struct entry){ blk, blocks_for(h->len) };
	dir_n++;
	uclip_gen++;
}

/* The first run of `need` free blocks (-1: none); how many are free, and the
 * longest run */
static int find_run(int need, int *total, int *longest)
{
	uint8_t used[UCLIP_BLOCKS] = { 0 };
	int at = -1, run = 0;
	*total = *longest = 0;
	for (int i = 0; i < dir_n; i++)
		memset(used + dir[i].blk, 1, dir[i].n);
	for (int b = 0; b < UCLIP_BLOCKS; b++) {
		if (used[b]) {
			run = 0;
			continue;
		}
		run++;
		(*total)++;
		if (run > *longest)
			*longest = run;
		if (run == need && at < 0)
			at = b - need + 1;
	}
	return at;
}

/* ------------------------------------------------------------- tidying */

/* One block a turn, so Bluetooth and the rest go on in between. A clip is
 * complete in its new place before its header there becomes valid, and the
 * old one is only erased after that. Moving it by less than its own length
 * writes over the old copy though: power lost right then loses that clip. */
static void move_step(void)
{
	if (!mv_n) {			/* the next clip with a gap before it */
		int at = 0;
		for (;;) {
			struct entry *e = NULL;
			for (int i = 0; i < dir_n; i++)
				if (dir[i].blk >= at && (!e || dir[i].blk < e->blk))
					e = &dir[i];
			if (!e) {
				moving = 0;
				return;
			}
			if (e->blk > at) {
				mv_from = e->blk;
				mv_to = at;
				mv_n = e->n;
				mv_i = 0;
				dir_remove(e);
				break;
			}
			at += e->n;
		}
	}
	uintptr_t src = blk_addr(mv_from + mv_i), dst = blk_addr(mv_to + mv_i);
	int bad = flash_erase_block(mv_to + mv_i);
	for (int off = 0; off < UCLIP_BLOCK && !bad; off += sizeof(wbuf)) {
		int skip = !mv_i && !off ? 4 : 0;	/* the magic comes last */
		bad = flash_write(dst + off + skip, (const uint8_t *)src + off + skip,
				  sizeof(wbuf) - skip);
	}
	if (bad) {		/* give up on this one: worn-out flash */
		moving = mv_n = 0;
		return;
	}
	if (++mv_i == mv_n) {
		uint32_t magic = MAGIC;
		flash_write(blk_addr(mv_to), &magic, 4);
		if (mv_from >= mv_to + mv_n)
			flash_erase_block(mv_from);	/* else it's overwritten already */
		if (hdr_ok((const struct uclip_hdr *)blk_addr(mv_to), mv_to))
			dir_add(mv_to);
		mv_n = 0;
	}
}

static uint16_t uclip_task(tmosTaskID id, uint16_t events)
{
	if (events & EVT_MOVE) {
		if (moving)
			move_step();
		if (moving)
			tmos_set_event(uclip_taskid, EVT_MOVE);
		return events ^ EVT_MOVE;
	}
	return 0;
}

/* ------------------------------------------------------------- for the menu and the player */

void uclip_init(void)
{
	uclip_taskid = TMOS_ProcessEventRegister(uclip_task);
	up_active = moving = mv_n = keep_id = dir_n = 0;
	for (int b = 0; b < UCLIP_BLOCKS; ) {
		const struct uclip_hdr *h = (const struct uclip_hdr *)blk_addr(b);
		if (!hdr_ok(h, b)) {
			b++;
		} else if (entry_by_id(h->id)) {
			/* power went between a move's last two steps: the copy
			 * further down is complete, this is the old one */
			flash_erase_block(b++);
		} else {
			dir_add(b);
			b += blocks_for(h->len);
		}
	}
}

#define BUILTIN ((const struct uclip_hdr *)jumpy_default)

/* the built-in clock comes first of the clocks, unless it was removed */
int uclips_count(int kind)
{
	int n = kind == CLIP_KIND_CLOCK && builtin_clock_on();
	for (int i = 0; i < dir_n; i++)
		n += uclip_kind(entry_hdr(&dir[i])) == kind;
	return n;
}

const struct uclip_hdr *uclip_nth(int kind, int n)
{
	if (kind == CLIP_KIND_CLOCK && builtin_clock_on() && n-- == 0)
		return BUILTIN;
	for (int i = 0; i < dir_n; i++)
		if (uclip_kind(entry_hdr(&dir[i])) == kind && n-- == 0)
			return entry_hdr(&dir[i]);
	return NULL;
}

const struct uclip_hdr *uclip_by_id(int id)
{
	if (!id)
		return builtin_clock_on() ? BUILTIN : NULL;
	struct entry *e = entry_by_id(id);
	return e ? entry_hdr(e) : NULL;
}

int uclip_busy(void)
{
	return up_active || moving || keep_id;
}

/* ------------------------------------------------------------- the commands */

static uint32_t crc32(const uint8_t *p, uint32_t n)
{
	static const uint32_t tab[16] = {
		0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190, 0x6B6B51F4,
		0x4DB26158, 0x5005713C, 0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C,
		0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C };
	uint32_t c = 0xFFFFFFFF;
	while (n--) {
		c ^= *p++;
		c = (c >> 4) ^ tab[c & 15];
		c = (c >> 4) ^ tab[c & 15];
	}
	return ~c;
}

static void reply(uint8_t step, int8_t status, const void *data, int n)
{
	uint8_t r[64] = { 'U', 'C', 'L', step, (uint8_t)status };
	if (data && n > 0)
		memcpy(r + 5, data, n > 59 ? 59 : n);
	ng_send_reply(r, sizeof(r));
}

static uint16_t get16(const uint8_t *p)
{
	return p[0] | p[1] << 8;
}

static uint32_t get32(const uint8_t *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

static int8_t delete(struct entry *e)
{
	int blk = e->blk;
	dir_remove(e);
	return flash_erase_block(blk) ? -3 : 0;
}

static uint8_t new_id(void)
{
	/* after the newest, so it comes last in the menu; once they run out,
	 * the first free one */
	int id = dir_n ? entry_hdr(&dir[dir_n - 1])->id + 1 : 1;
	if (id > 255)
		for (id = 1; entry_by_id(id); id++)
			;
	return id;
}

static int8_t begin(const uint8_t *v, uint16_t len)
{
	if (len < 8)
		return -2;
	struct uclip_hdr h = { .magic = MAGIC, .len = get32(v), .frames = get16(v + 4),
			       .ms = get16(v + 6) };
	if (!h.len || h.len > UCLIP_MAX || !h.frames || h.ms < 10 || h.ms > 2000)
		return -1;
	for (int i = 0; i < 11 && 8 + i < len && v[8 + i]; i++)
		h.name[i] = v[8 + i];
	h.extra = len >= 22 ? get16(v + 20) : 0;
	h.src = len >= 24 ? get16(v + 22) : 0;
	h.kind = len >= 25 ? v[24] : CLIP_KIND_CLIP;
	if ((uint32_t)h.extra + h.src >= h.len || uclip_kind(&h) > CLIP_KIND_CLOCK
	    || h.kind > 0x3F)
		return -1;
	up_active = 0;

	struct entry *old = NULL;
	for (int i = 0; i < dir_n && !old; i++)
		if (uclip_kind(entry_hdr(&dir[i])) == uclip_kind(&h)
		    && !memcmp(entry_hdr(&dir[i])->name, h.name, sizeof(h.name)))
			old = &dir[i];
	int need = blocks_for(h.len), total, longest;
	find_run(need, &total, &longest);
	if (need > total + (old ? old->n : 0))
		return -6;
	if (keep_id && keep_kind == h.kind && !memcmp(keep_name, h.name, sizeof(h.name))
	    && !entry_by_id(keep_id))
		h.id = keep_id;		/* the retry after a tidy-up */
	keep_id = 0;
	if (old) {
		h.id = entry_hdr(old)->id;
		if (delete(old))
			return -3;
	}
	int blk = find_run(need, &total, &longest);
	if (blk < 0) {
		keep_id = h.id;
		keep_kind = h.kind;
		memcpy(keep_name, h.name, sizeof(keep_name));
		return -7;
	}
	if (!h.id) {
		h.id = new_id();
		playlist_forget(h.id);	/* not what was meant with it */
	}
	memset(erased, 0, sizeof(erased));
	if (flash_erase_block(blk))
		return -3;
	erased[0] = 1;
	up = h;
	up_blk = blk;
	up_active = 1;
	return 0;
}

static int8_t data(const uint8_t *v, uint16_t len)
{
	if (!up_active)
		return -4;
	if (len < 4)
		return -2;
	uint32_t off = get32(v);
	int n = len - 4;
	if ((off & 3) || (n & 3) || n > (int)sizeof(wbuf) || off > up.len
	    || off + n > ((up.len + 3) & ~3u))
		return -1;
	if (!n)
		return 0;
	uint32_t a = HDR + off;
	for (int b = a / UCLIP_BLOCK; b <= (int)((a + n - 1) / UCLIP_BLOCK); b++)
		if (!(erased[b >> 3] & (1 << (b & 7)))) {
			if (flash_erase_block(up_blk + b))
				return -3;
			erased[b >> 3] |= 1 << (b & 7);
		}
	return flash_write(blk_addr(up_blk) + a, v + 4, n) ? -3 : 0;
}

static int8_t end(const uint8_t *v, uint16_t len)
{
	if (!up_active)
		return -4;
	if (len < 4)
		return -2;
	up_active = 0;
	up.crc = get32(v);
	if (crc32((const uint8_t *)blk_addr(up_blk) + HDR, up.len) != up.crc)
		return -5;
	up.check = hdr_check(&up);
	if (flash_write(blk_addr(up_blk), &up, HDR)
	    || !hdr_ok((const struct uclip_hdr *)blk_addr(up_blk), up_blk))
		return -3;
	dir_add(up_blk);
	return 0;
}

uint8_t uclip_cmd(uint8_t *val, uint16_t len)
{
	if (len < 1)
		return -2;
	uint8_t step = val[0];
	const uint8_t *v = val + 1;
	len--;
	int8_t st;
	/* before uclip_init() (the charging screen) every block looks free */
	if ((moving && step <= 3) || uclip_taskid == INVALID_TASK_ID) {
		reply(step, -8, NULL, 0);
		return -8;
	}
	switch (step) {
	case 0: st = begin(v, len); break;
	case 1: st = data(v, len); break;
	case 2: st = end(v, len); break;
	case 3: {
		struct entry *e = NULL;
		if (len && !v[0]) {
			st = !builtin_clock_on();
			if (!st) {
				builtin_clock_set(0);
				playlist_forget(0);
				uclip_gen++;
			}
			break;
		}
		if (len)
			e = entry_by_id(v[0]);
		else if (uclips_count(CLIP_KIND_CLIP))
			e = entry_by_id(uclip_nth(CLIP_KIND_CLIP, uclips_count(CLIP_KIND_CLIP) - 1)->id);
		if (e)
			playlist_forget(entry_hdr(e)->id);
		st = e ? delete(e) : 1;
		keep_id = 0;
		break;
	}
	case 4: {
		int n = len ? v[0] : uclips_count(CLIP_KIND_CLIP) - 1;
		int on = builtin_clock_on();
		const struct uclip_hdr *h = n < 0 ? NULL : n == 0x80 ? BUILTIN : n & 0x80
			? uclip_nth(CLIP_KIND_CLOCK, (n & 0x7F) - 1 + on) : uclip_nth(CLIP_KIND_CLIP, n);
		reply(4, !h || (n == 0x80 && !on), h, HDR);
		return 0;
	}
	case 5: {
		int total, longest;
		find_run(UCLIP_BLOCKS + 1, &total, &longest);
		uint8_t d[7] = { 5, UCLIP_BLOCKS, total, longest, uclips_count(CLIP_KIND_CLIP),
				 uclips_count(CLIP_KIND_CLOCK) - builtin_clock_on(), moving };
		reply(5, 0, d, sizeof(d));
		return 0;
	}
	case 6:
		up_active = 0;
		if (!moving) {
			mv_n = 0;
			moving = 1;
			tmos_set_event(uclip_taskid, EVT_MOVE);
		}
		st = 0;
		break;
	case 7: {
		if (len < 6) { st = -2; break; }
		const struct uclip_hdr *h = v[0] ? uclip_by_id(v[0]) : BUILTIN;
		uint32_t off = get32(v + 1);
		int n = v[5] > 56 ? 56 : v[5];
		if (!h) { st = 1; break; }
		if (off > h->len || off + n > h->len) { st = -1; break; }
		reply(7, 0, (const uint8_t *)(h + 1) + off, n);
		return 0;
	}
	case 8:
		builtin_clock_set(1);
		uclip_gen++;
		st = 0;
		break;
	default:
		st = -1;
	}
	reply(step, st, NULL, 0);
	return st;
}
