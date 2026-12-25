#ifndef __RTC_H__
#define __RTC_H__

#include <stdint.h>

/* What the badge keeps about its clock across power-off (inside main.c's
 * persist page): when it switched off, and how fast the RTC runs while off
 * (it runs on the internal RC oscillator then). 16 bytes. */
struct rtc_persist {
	uint8_t magic, flags, check;
	uint8_t doubt;			/* s the time may have been wrong then */
	uint32_t off_lo, off_hi;	/* RTC ticks when it switched off */
	int32_t rate_ppm;		/* ticks counted off per 1e6 real ticks */
};
#define RTC_P_OFF  1	/* off_* is valid */
#define RTC_P_RATE	16	/* rate_ppm is learned (2 before v75: learned from bad
				 * calibrations, not used) */
#define RTC_P_GOOD 4	/* the time was trusted when it switched off */
#define RTC_P_SET  8	/* and set since the start before */

/* How much to trust the time */
enum {
	RTC_Q_UNKNOWN,	/* never set (the RTC started over at 2020) */
	RTC_Q_GUESS,	/* was off for long and the off-speed isn't known yet */
	RTC_Q_ESTIMATE,	/* was off, corrected with the learned off-speed, or
			 * so shortly that the usual one is good enough */
	RTC_Q_SET,	/* set since this start: crystal-accurate */
};

/* At boot, once the persist page is loaded: corrects the time for the
 * time off and remembers what it needs to learn the off-speed */
void rtc_boot(struct rtc_persist *p);
int rtc_time_quality(void);
/* later in the boot: a clock that seemed unset gets a second look, and a start
 * at 2020 if it is */
void rtc_boot_unset(void);
/* how the last start went, 7 bytes: quality + 1, the RTC_P_ flags it found, doubt,
 * rate_ppm i32 */
void rtc_boot_report(uint8_t *r);

/* Set the RTC. Safe from any context, unlike RTC_InitTime(): see rtc.c.
 * Returns 0 when the new time took, -1 if the RTC never accepted it (the
 * clock is then left as it was, and nothing hangs). Also the reference for
 * the crystal time, and when it follows a time off, what teaches the badge
 * its off-speed. */
int rtc_set(uint16_t y, uint16_t mon, uint16_t d, uint16_t h, uint16_t m, uint16_t s);
int rtc_set_ms(uint16_t y, uint16_t mon, uint16_t d, uint16_t h, uint16_t m,
	       uint16_t s, uint16_t ms);

/* The time, by the crystal while the badge runs (see rtc.c); use it in
 * place of RTC_GetTime() wherever the time is shown or reported */
void rtc_get_time(uint16_t *py, uint16_t *pmon, uint16_t *pd,
		  uint16_t *ph, uint16_t *pm, uint16_t *ps);

/* milliseconds since midnight, by the crystal */
uint32_t rtc_ms_of_day(void);

/* milliseconds by the crystal, from the first use on; from boot, before
 * rtc_boot() too. DelayMs() runs long: the LED interrupt takes its share */
uint32_t uptime_ms(void);

/* every 30 s from task context: now and then puts the RTC back on time */
void rtc_discipline(void);

/* switching off: write the crystal's time into the RTC and note when */
void rtc_poweroff(void);

/* Calibrate the internal 32 kHz oscillator with interrupts off (boot only:
 * it takes a few ms) */
void rtc_calibrate_lsi(void);

/* main.c: write the persist page now (task context) or soon (any context) */
void persist_save_now(void);
void persist_save_later(void);

#endif /* __RTC_H__ */
