#ifndef __PET_H__
#define __PET_H__

#include <stdint.h>

/* The pet: one of the demos (DEMO_PET), with its own keys */
void pet_init(void);	/* on show from now on */
void pet_frame(void);
void pet_wait(void);	/* instead of it: what's going on waits */
void pet_pick(void);	/* the top button */
void pet_do(void);	/* the bottom one */
void pet_load(void);	/* at boot */
uint8_t pet_cmd(uint8_t *val, uint16_t len);	/* ng misc 21, for backups: see pet.c */
void pet_take(void);	/* the pet that came in with it; task context */
void pet_take_later(void);	/* main.c: calls that soon */
void pet_save(void);	/* if there's something new; task context */

#endif /* __PET_H__ */
