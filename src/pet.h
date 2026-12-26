#ifndef __PET_H__
#define __PET_H__

/* The pet: one of the demos (DEMO_PET), with its own keys */
void pet_init(void);	/* on show from now on */
void pet_frame(void);
void pet_pick(void);	/* the top button */
void pet_do(void);	/* the bottom one */
void pet_save(void);	/* if there's something new; task context */

#endif /* __PET_H__ */
