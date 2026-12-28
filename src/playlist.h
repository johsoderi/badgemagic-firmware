#ifndef __PLAYLIST_H__
#define __PLAYLIST_H__

#include <stdint.h>

/* The playlist: clips and clocks taking turns by themselves. This is the list
 * and how it's kept; main.c does the showing. */
#define PLAYLIST_MAX	50

extern volatile uint8_t playlist_on;	/* it's what the badge is showing */

void playlist_load(void);		/* at boot */
void playlist_save(void);		/* task context */
void playlist_rewind(void);		/* start with the first one */
int playlist_next(void);		/* the id whose turn it is, -1: there's nothing to play */
int playlist_secs(void);		/* how long each shows */
/* userclip.c: this id has no clip any more, or gets another one (any context) */
void playlist_forget(int id);
/* whether the badge has its built-in clock: it can be removed and brought back.
 * Kept with the playlist, as its page is written from any context. */
int builtin_clock_on(void);
void builtin_clock_set(int on);
/* ng misc 20, see playlist.c */
uint8_t playlist_cmd(uint8_t *val, uint16_t len);

/* main.c, any context: */
void playlist_save_later(void);
int playlist_play_request(void);	/* 0, or -4: not now */
/* demos.c, a clip is at its end: 1 = something else comes now */
int playlist_loop_end(void);
void playlist_skip(void);			/* KEY2: the next one now */
void playlist_clip_gone(void);		/* the clip on show was removed */

#endif /* __PLAYLIST_H__ */
