#ifndef __SCRIPT_H__
#define __SCRIPT_H__

#include <stdint.h>

/* Clocks with a script: sprites that are shown and moved by the time of day.
 * The whole picture follows from the time, nothing is counted, so it is always
 * in step with the clock. The apps compile the script's text (badgetool.py
 * script_compile(), and the same in the web app) into the clip's extra block:
 *
 *   2 bg fg nslots gw gh nglyphs rot   (rot: quarter turns clockwise, stage to badge)
 *   slots and digits as in a version 1 block (clock_init() in demos.c), if nslots
 *   n, n levels              a sprite pixel's value v > 0 shows as levels[v - 1]
 *   ground, its level        rows from the bottom, 0 = none
 *   n, n x (offset u16, w, h)   the sprites; a nibble a pixel, high first, in
 *                            rows without gaps, 0 = see-through; offset from the 2
 *   n, n characters, the first one at the back:
 *     x i8, y i8, flags (1: mirrored), size u16 of the rest
 *     timeline: always
 *     n, n events, the most important first:
 *       kind (0 by the clock, 1 the button), chance %, n timelines (one is
 *       picked), id, size u16 of the rest, period, phase, the earliest start
 *       and the latest end of the timelines (i32 ms), the timelines
 *   the sprites' pixels
 * timeline: start, end (i32 ms, from the event), n steps, size u16 of the steps
 * step: at i32 ms, op, n, n bytes. Always loops at its end, 0 = never.
 * What an event does goes on top of always: its sprite instead, its moves added. */
enum { SCR_SHOW, SCR_MOVE, SCR_FLIP, SCR_HIDE };
/* SHOW: ms a sprite u16, flags (1: stay on the last one), sprites
 * MOVE: whom (0 itself, 1 the clock), shape, dx i8, dy i8 (up), ms u16
 * FLIP: on    HIDE: whom, on */
enum { SCR_STEADY, SCR_UP, SCR_DOWN, SCR_HOP };

#define SCR_CHARS 4
#define SCR_DAY   86400000

struct scene {
	struct { int16_t spr, x, y; uint8_t flip, hide; } ch[SCR_CHARS];	/* spr -1: none */
	int16_t clock_x, clock_y;
	uint8_t clock_hide, n;
};

/* 1 if every part of the n bytes is as it should be: the rest relies on it */
int script_check(const uint8_t *e, int n);
int script_has_press(const uint8_t *e);

/* ms of the day, the day's number (for the chances) and ms since the button was
 * pressed (-1: it wasn't) -> the scene. Returns bits: 1 an event of the clock is
 * on, 2 one of the button */
int script_eval(const uint8_t *e, int32_t ms, int32_t day, int32_t press, struct scene *s);

/* the scene as 44 x 11 levels; digit: which one each of HHMMSS shows, 0-9, 10 = '-' */
void script_draw(const uint8_t *e, const struct scene *s, const uint8_t *digit, uint8_t *lv);

#endif /* __SCRIPT_H__ */
