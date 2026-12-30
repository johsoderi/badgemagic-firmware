/* The badge's clock. What was measured, what went wrong before and how to look
 * into it: src/CLOCK.md, read that first.
 *
 * The RTC counts the chip's internal 32 kHz RC oscillator (the board has no
 * 32 kHz crystal), which is only as good as its calibration and wanders with
 * temperature. Two things here:
 *
 * 1. Setting it without hanging. WCH's RTC_InitTime() opens the "safe
 *    access" window and then writes the RTC mode register, which only takes
 *    inside that window, with interrupts on, and then waits without a limit
 *    for the load to show. The LED tick (TMR0, top priority, thousands of
 *    times a second) now and then lands inside the window; the write is
 *    dropped and it spins forever - in the USB interrupt when the time is
 *    set over USB, which froze the whole badge. Here interrupts are off just
 *    around each window + write, every wait has a limit, and a load that
 *    didn't take is tried again.
 *
 * 2. Keeping time right while the badge is on. WCH's Calibration_LSI()
 *    times the oscillator in software, so an interrupt in the middle spoils
 *    it: recalibrating every 30 s with the display running left the clock
 *    15-20 % fast or slow for each 30 s (measured with badgetool drift).
 *    Writing the RTC often is no way out either: TMOS uses it as its own
 *    clock. So while the badge runs, the time comes from SysTick, which
 *    counts the 60 MHz system clock off the 32 MHz crystal: the time at the
 *    last setting plus the crystal's count since (rtc_get_time()). The RTC
 *    itself is only written when the time is set, when the badge switches
 *    off (rtc_poweroff(), so the time off starts right), and every 10 minutes
 *    if it has wandered more than a quarter second.
 *
 * 3. The time off. Switched off, only the RTC runs, on the RC oscillator,
 *    at the speed it was calibrated to, more or less. So the badge notes when it
 *    switched off; the next time the clock is set after a start, it compares
 *    how long it really was off with what the RTC counted and keeps that
 *    ratio (rate_ppm); from then on each start corrects the time off by it.
 *    Before that it trusts the RTC for a few minutes off, and not for more.
 *    rtc_time_quality() says how far to trust the result.
 */
#include "rtc.h"
#include "CH58x_common.h"

#define WAIT_LOOPS 20000	/* > 2 periods of the 32 kHz clock at 60 MHz */
#define TRIES 5
#define TICKS_2S (1ULL << 16)	/* the RTC's 32K counter rolls over every 2 s */
#define TICKS_DAY (43200ULL * TICKS_2S)

/* wait for the 32 kHz clock pin to read high (RTC_InitTime does the same,
 * so the load lines up with the RTC's clock) */
static int wait_32k_high(void)
{
	for (int i = 0; i < WAIT_LOOPS; i++) {
		uint8_t a = R8_CK32K_CONFIG & RB_32K_CLK_PIN;
		uint8_t b = R8_CK32K_CONFIG & RB_32K_CLK_PIN;
		if (a == b && a)
			return 0;
	}
	return -1;
}

static void load(uint32_t trig, uint8_t bit)
{
	uint32_t irq;
	SYS_DisableAllIrq(&irq);
	sys_safe_access_enable();
	R32_RTC_TRIG = trig;
	R8_RTC_MODE_CTRL |= bit;
	sys_safe_access_disable();
	SYS_RecoverIrq(irq);
}

/* load days and the 2 s + 32K counters */
static int rtc_load(uint32_t day, uint32_t lo)
{
	for (int tr = 0; tr < TRIES; tr++) {
		if (wait_32k_high())
			continue;
		load(day, RB_RTC_LOAD_HI);
		int ok = 0;
		for (int i = 0; i < WAIT_LOOPS; i++)
			if ((R32_RTC_CNT_DAY & 0x3FFF) == (day & 0x3FFF)) {
				ok = 1;
				break;
			}
		if (!ok)
			continue;
		load(lo, RB_RTC_LOAD_LO);
		return 0;
	}
	return -1;
}

/* ---- the crystal reference */

static void systick_start(void)
{
	if (SysTick->CTLR & SysTick_CTLR_STE)
		return;
	/* free running, counting up from HCLK, no reload, no interrupt */
	SysTick->CMP = ~0ULL;
	SysTick->CTLR = SysTick_CTLR_INIT | SysTick_CTLR_STCLK | SysTick_CTLR_STE;
}

static uint64_t systick_now(void)
{
	uint32_t hi, lo;
	volatile uint32_t *c = (volatile uint32_t *)&SysTick->CNT;
	do {
		hi = c[1];
		lo = c[0];
	} while (hi != c[1]);
	return (uint64_t)hi << 32 | lo;
}

uint32_t uptime_ms(void)
{
	systick_start();
	return systick_now() / (FREQ_SYS / 1000);
}

/* the RTC as one count of 32K ticks since its start */
static uint64_t rtc_ticks(void)
{
	uint32_t d, s, t;
	do {
		d = R32_RTC_CNT_DAY & 0x3FFF;
		s = R16_RTC_CNT_2S;
		t = R16_RTC_CNT_32K;
	} while (d != (R32_RTC_CNT_DAY & 0x3FFF) || s != R16_RTC_CNT_2S);
	return d * TICKS_DAY + s * TICKS_2S + t;
}

static int anchored;

#define RTC_P_MAGIC 0x52	/* 'R' */
#define LEARN_MIN_OFF (600ULL * 32768)	/* learn only from 10+ min off */
/* Until it's learned the RTC is taken as right, and how far off it may be as 1/50
 * of the time off (one badge: 0.4 % at most, in 5 minutes at room temperature).
 * The time is shown while that adds up to a minute at most: off for 50 minutes or
 * so. */
#define DOUBT_PART 50
#define DOUBT_MAX 60
static struct rtc_persist *pst;	/* main.c's, from rtc_boot() */
static int quality = RTC_Q_UNKNOWN;
static unsigned doubt;	/* s, see DOUBT_PART */
static uint8_t boot_flags, boot_quality;
/* what the first setting after a start learns from */
static int lc_valid;
static uint64_t lc_off, lc_counted, lc_sys;
static uint64_t a_sys, a_rtc;	/* a moment: SysTick count, RTC ticks then */

/* take the RTC as it is now as the reference (boot) */
static void anchor_to_rtc(void)
{
	uint32_t irq;
	systick_start();
	SYS_DisableAllIrq(&irq);
	a_rtc = rtc_ticks();
	a_sys = systick_now();
	anchored = 1;
	SYS_RecoverIrq(irq);
}

/* now, in RTC ticks (32768 a second), by the crystal. Worked out with the
 * interrupts on: the division takes 15 us (div64.c), a clock asks a hundred times a
 * second, and the LEDs that were lit when it began stayed lit until it was done:
 * a column lit up now and then (v85 to v113). */
static uint64_t now_ticks(void)
{
	if (!anchored)
		anchor_to_rtc();
	uint32_t irq;
	SYS_DisableAllIrq(&irq);
	uint64_t sys = a_sys, rtc = a_rtc, dsys = systick_now() - sys;
	SYS_RecoverIrq(irq);
	uint64_t hz = GetSysClock();
	uint64_t t = rtc + dsys * 32768 / hz;
	/* move the reference up once a day so the product above can't
	 * overflow (it would after ~50 days) */
	if (dsys > 86400 * hz) {
		SYS_DisableAllIrq(&irq);
		if (a_sys == sys) {	/* not set from USB meanwhile */
			a_sys += dsys;
			a_rtc = t;
		}
		SYS_RecoverIrq(irq);
	}
	return t;
}

/* RTC ticks -> date, the way RTC_GetTime() does it */
static void ticks_to_date(uint64_t t, uint16_t *py, uint16_t *pmon, uint16_t *pd,
			  uint16_t *ph, uint16_t *pm, uint16_t *ps)
{
	uint32_t day = t / TICKS_DAY;
	uint32_t sec = (uint32_t)(t % TICKS_DAY) / 32768;
	uint16_t y = BEGYEAR, mon = 0;
	while (day >= YearLength(y)) {
		day -= YearLength(y);
		y++;
	}
	while (day >= monthLength(IsLeapYear(y), mon)) {
		day -= monthLength(IsLeapYear(y), mon);
		mon++;
	}
	*py = y;
	*pmon = mon + 1;
	*pd = day + 1;
	*ph = sec / 3600;
	*pm = sec % 3600 / 60;
	*ps = sec % 60;
}

uint32_t rtc_ms_of_day(void)
{
	return (uint32_t)((now_ticks() % TICKS_DAY) * 1000 / 32768);
}

void rtc_get_time(uint16_t *py, uint16_t *pmon, uint16_t *pd,
		  uint16_t *ph, uint16_t *pm, uint16_t *ps)
{
	ticks_to_date(now_ticks(), py, pmon, pd, ph, pm, ps);
}

/* write the crystal's time into the RTC if they differ by more than
 * max_err ticks; task context */
static void sync(int64_t max_err)
{
	uint64_t t = now_ticks();
	int64_t err = (int64_t)(rtc_ticks() - t);
	if (err > max_err || err < -max_err) {
		uint64_t want = now_ticks();	/* again: the read above took a moment */
		rtc_load(want / TICKS_DAY, (uint32_t)(want % TICKS_DAY));
	}
}


void rtc_discipline(void)
{
	static int n;
	if (!anchored) {
		anchor_to_rtc();
		return;
	}
	if (++n >= 20) {	/* called every 30 s: every 10 min */
		n = 0;
		sync(32768 / 4);
	}
}

static uint8_t pst_check(const struct rtc_persist *p)
{
	const uint8_t *b = (const uint8_t *)p;
	uint8_t c = 0x5A;
	for (unsigned i = 0; i < sizeof(*p); i++)
		if (i != 2)	/* the check byte itself */
			c = (uint8_t)((c << 1 | c >> 7) ^ b[i]);
	return c;
}

static void pst_seal(void)
{
	pst->magic = RTC_P_MAGIC;
	pst->check = pst_check(pst);
}

int rtc_time_quality(void)
{
	return quality;
}

void rtc_boot(struct rtc_persist *p)
{
	pst = p;
	if (p->magic != RTC_P_MAGIC || p->check != pst_check(p)) {
		p->flags = 0;
		p->rate_ppm = 0;
		p->doubt = 0;
	}
	boot_flags = p->flags;
	boot_quality = RTC_Q_UNKNOWN;
	anchor_to_rtc();
	uint64_t raw = a_rtc;
	uint16_t y, mo, d, h, mi, s;
	ticks_to_date(raw, &y, &mo, &d, &h, &mi, &s);
	uint64_t off = (uint64_t)p->off_hi << 32 | p->off_lo;

	if (y < 2025) {
		quality = RTC_Q_UNKNOWN;	/* it started over: rtc_boot_unset() */
		return;
	} else if ((p->flags & RTC_P_OFF) && raw >= off) {
		uint64_t counted = raw - off;
		lc_off = off;
		lc_counted = counted;
		lc_sys = a_sys;
		lc_valid = (p->flags & RTC_P_SET) != 0;	/* off is right */
		quality = RTC_Q_GUESS;
		int known = (p->flags & RTC_P_RATE) && p->rate_ppm > 0;
		uint64_t d = p->doubt;
		if (!known)
			d += counted / (32768 * DOUBT_PART) + 1;
		if ((p->flags & RTC_P_GOOD) && d <= DOUBT_MAX) {
			int64_t rate = known ? p->rate_ppm : 1000000;
			int64_t more = (int64_t)counted * (1000000 - rate) / rate;
			uint64_t t = raw + more;
			doubt = d;
			/* shown by the crystal, so if the RTC doesn't take it
			 * now, rtc_discipline() or rtc_poweroff() tries again */
			rtc_load(t / TICKS_DAY, (uint32_t)(t % TICKS_DAY));
			uint32_t irq;
			SYS_DisableAllIrq(&irq);
			a_rtc = t;
			a_sys = lc_sys;	/* raw was read then */
			SYS_RecoverIrq(irq);
			quality = RTC_Q_ESTIMATE;
		}
	} else {
		quality = RTC_Q_GUESS;	/* e.g. a reset without switching off */
	}
	boot_quality = quality;
	if (p->flags & RTC_P_OFF) {	/* used: a stale one must not count again */
		p->flags &= ~RTC_P_OFF;
		pst_seal();
		persist_save_later();
	}
}

/* the clock was just set to set_ticks: learn the off-speed if this is the
 * first setting after a time off */
static void learn(uint64_t set_ticks)
{
	if (!lc_valid || !pst)
		return;
	lc_valid = 0;
	uint64_t since = (systick_now() - lc_sys) * 32768 / GetSysClock();
	int64_t true_off = (int64_t)(set_ticks - since - lc_off);
	if (true_off < (int64_t)LEARN_MIN_OFF)
		return;
	int64_t rate = (int64_t)(lc_counted * 1000000 / (uint64_t)true_off);
	if (rate < 500000 || rate > 1500000)
		return;		/* not believable: something else happened */
	if (pst->flags & RTC_P_RATE)
		rate = (rate + pst->rate_ppm) / 2;	/* settle over a few */
	pst->rate_ppm = (int32_t)rate;
	pst->flags |= RTC_P_RATE;
	pst_seal();
	persist_save_later();
}

static int lsi_right(void);

void rtc_poweroff(void)
{
	/* the speed it has now is the one it keeps while off */
	if (!lsi_right())
		rtc_calibrate_lsi();
	sync(32768 / 100);	/* 10 ms: the time off starts right */
	if (!pst)
		return;
	uint64_t t = now_ticks();
	pst->off_lo = (uint32_t)t;
	pst->off_hi = (uint32_t)(t >> 32);
	pst->flags &= ~(RTC_P_GOOD | RTC_P_SET);
	pst->flags |= RTC_P_OFF | (quality >= RTC_Q_ESTIMATE ? RTC_P_GOOD : 0)
		| (quality == RTC_Q_SET ? RTC_P_SET : 0);
	pst->doubt = doubt;
	pst_seal();
	persist_save_now();
}

int rtc_set(uint16_t y, uint16_t mon, uint16_t d, uint16_t h, uint16_t m, uint16_t s)
{
	return rtc_set_ms(y, mon, d, h, m, s, 0);
}

int rtc_set_ms(uint16_t y, uint16_t mon, uint16_t d, uint16_t h, uint16_t m,
	       uint16_t s, uint16_t ms)
{
	uint32_t day = 0;
	for (uint16_t yr = BEGYEAR; yr < y; yr++)
		day += YearLength(yr);
	for (uint16_t mo = 1; mo < mon; mo++)
		day += monthLength(IsLeapYear(y), mo - 1);
	day += d - 1;
	if (ms > 999)
		ms = 999;
	uint32_t sec2 = (h % 24) * 1800 + m * 30 + s / 2;
	uint32_t lo = sec2 << 16 | (((s & 1) * 1000u + ms) * 32768 / 1000);

	int r = rtc_load(day, lo);
	if (!r) {	/* the new time is the reference from now */
		uint64_t t = day * TICKS_DAY + lo;
		uint32_t irq;
		systick_start();
		SYS_DisableAllIrq(&irq);
		a_rtc = t;
		a_sys = systick_now();
		anchored = 1;
		SYS_RecoverIrq(irq);
		learn(t);
		quality = RTC_Q_SET;
		doubt = 0;
	}
	return r;
}

void rtc_boot_report(uint8_t *r)
{
	int32_t rate = pst ? pst->rate_ppm : 0;
	r[0] = boot_quality + 1;
	r[1] = boot_flags;
	r[2] = doubt;
	for (int i = 0; i < 4; i++)
		r[3 + i] = rate >> 8 * i;
}

/* The RTC sits in the always-on domain and survives resets and shutdown as long
 * as the battery holds, so it is only reset when it is unset. Not in rtc_boot():
 * that runs right after the reset, and a count that isn't there yet must not
 * cost the time. */
void rtc_boot_unset(void)
{
	uint16_t y, mo, d, h, mi, s;
	uint32_t was_on = PFIC_GetStatusIRQ(USB_IRQn);
	PFIC_DisableIRQ(USB_IRQn);	/* it sets the time, too */
	if (quality == RTC_Q_UNKNOWN && pst) {
		ticks_to_date(rtc_ticks(), &y, &mo, &d, &h, &mi, &s);
		if (y >= 2025) {
			rtc_boot(pst);
		} else {
			rtc_set(2020, 1, 1, 0, 0, 0);
			quality = RTC_Q_UNKNOWN;
			pst->flags &= ~RTC_P_OFF;	/* saved with the next change */
			pst_seal();
		}
	}
	if (was_on)
		PFIC_EnableIRQ(USB_IRQn);
}

/* how far the 32 kHz clock is from right, in ppm, against the crystal: 8 ms.
 * Interrupts off */
static int lsi_error(void)
{
	uint16_t c = R16_RTC_CNT_32K, n;
	uint32_t t0, t;
	systick_start();
	t0 = (uint32_t)systick_now();
	while (R16_RTC_CNT_32K == c)	/* the start of a tick */
		if ((uint32_t)systick_now() - t0 > FREQ_SYS / 1000)
			return 1000000;		/* it stands still */
	c = R16_RTC_CNT_32K;
	t0 = (uint32_t)systick_now();
	do {
		n = R16_RTC_CNT_32K - c;
		t = (uint32_t)systick_now() - t0;
	} while (n < 256 && t < FREQ_SYS / 50);
	return (int)((int64_t)n * FREQ_SYS * 1000000 / 32768 / t) - 1000000;
}

static int lsi_right(void)
{
	uint32_t irq;
	SYS_DisableAllIrq(&irq);
	int e = lsi_error();
	SYS_RecoverIrq(irq);
	return e > -5000 && e < 5000;
}

/* WCH's Calibration_LSI() goes on from the value it finds, gives up after three
 * rounds and doesn't look at the result. The register has a coarse part (bits
 * 0-4) and a fine one (5-12) that wraps around, so now and then it ended 5-7 %
 * out, and the RTC keeps that speed while the badge is off (see CLOCK.md). So:
 * from the middle of the fine part, check, and again from elsewhere. */
void rtc_calibrate_lsi(void)
{
	static const uint8_t coarse[] = { 15, 11, 19, 7, 23 };
	uint32_t irq;
	SYS_DisableAllIrq(&irq);
	for (unsigned i = 0; i < sizeof(coarse); i++) {
		sys_safe_access_enable();
		R16_INT32K_TUNE = 128 << 5 | coarse[i];
		sys_safe_access_disable();
		Calibration_LSI(Level_128);
		if (lsi_right())
			break;
	}
	SYS_RecoverIrq(irq);
}
