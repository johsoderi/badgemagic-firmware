/* Mandelbrot zoom for the 11x44 badge, in 16 grey levels.
 *
 * Endless zoom into a few classic spots of the set, then back out to the
 * next one. Fixed point Q4.28 (the CH582 has no FPU): 32-bit values, 64-bit
 * products via the M extension. That resolves ~3.7e-9, enough for a zoom of
 * about 300 000x before the picture turns blocky.
 *
 * Loops through the spots endlessly (25 fps, driven by demos.c); any button
 * press goes back to the menu.
 */
#include "mandel.h"
#include "demos.h"
#include "leddrv.h"
#include "CH58x_common.h"
#include <string.h>

extern volatile int grey_active;

#define FRAC		28
#define FX(d)		((int32_t)((d) * (double)(1L << FRAC)))
#define FX_FOUR		((uint32_t)4 << FRAC)
#define FX_TWO		((int32_t)2 << FRAC)


#define STEP_START	FX(3.2 / LED_COLS)	/* whole set across the width */
#define STEP_MIN	64		/* in Q4.28 units: about 300 000x */
#define ZOOM_IN_NUM	1000		/* step *= 1000/1035 per frame */
#define ZOOM_IN_DEN	1035
#define ZOOM_OUT_NUM	1100		/* back out about 3x faster */
#define ZOOM_OUT_DEN	1000
#define MAX_ITER_CAP	160

/* the view starts on the whole set and slides onto the spot while zooming */
#define HOME_X		FX(-0.65)
#define HOME_Y		FX(0.0)

struct spot { int32_t x, y; };

/* Points on the boundary, so there is always detail to zoom into. */
static const struct spot spots[] = {
	{ FX(-0.7436438870),  FX(0.1318259042) },	/* Seahorse Valley spiral */
	{ FX(-1.7687788330),  FX(-0.0017389960) },	/* mini-brot on the needle */
	{ FX(-0.1010963638),  FX(0.9562865108) },	/* Misiurewicz point, top */
	{ FX(0.2925755),      FX(-0.0149977) },	/* Elephant Valley */
	{ FX(-1.2500600),     FX(0.0201200) },	/* spikes off the period-2 bulb */
};
#define SPOT_COUNT (sizeof(spots) / sizeof(spots[0]))

/* One palette cycle. LEDs look bright from about half on-time up, so the
 * cycle spends most of its steps in the low levels. 0 is kept for the set.
 * Each frame stretches the iteration counts it actually contains over one
 * cycle, so the bands stay wide at any depth instead of turning to noise. */
static const uint8_t palette[] = {
	1, 1, 2, 2, 3, 4, 5, 7, 9, 12, 15, 12, 9, 7, 5, 4, 3, 2,
};
#define PAL_LEN (sizeof(palette))

static int spot_idx;
static int32_t step;
static int zooming_out;
static uint8_t pal_phase;

static int iter_limit(void)
{
	/* more iterations the deeper we are: +10 per doubling of the zoom */
	int limit = 64;
	for (int32_t s = STEP_START; s > step && limit < MAX_ITER_CAP; s >>= 1)
		limit += 10;
	return limit;
}

/* centre of the view: home at the start, the spot itself at full zoom;
 * this keeps the spot at a fixed place on screen while zooming in */
static int32_t view_centre(int32_t home, int32_t spot)
{
	return spot + (int32_t)(((int64_t)(home - spot) * step) / STEP_START);
}

static void render(void)
{
	uint8_t (*iters)[LED_COLS] = (uint8_t (*)[LED_COLS])vis_mem;
	const struct spot *sp = &spots[spot_idx];
	int limit = iter_limit();
	int32_t vx = view_centre(HOME_X, sp->x);
	int32_t vy = view_centre(HOME_Y, sp->y);
	int nmin = limit, nmax = 0;

	for (int py = 0; py < LED_ROWS; py++) {
		/* pixel centres around the view centre; (2p - (N-1)) / 2 keeps it exact */
		int32_t ci = vy + (int32_t)(((int64_t)(2 * py - (LED_ROWS - 1)) * step) / 2);
		for (int px = 0; px < LED_COLS; px++) {
			int32_t cr = vx + (int32_t)(((int64_t)(2 * px - (LED_COLS - 1)) * step) / 2);
			int32_t zr = 0, zi = 0;
			int n;
			for (n = 0; n < limit; n++) {
				/* one step can take |z| from 2 to ~6.8, whose square
				 * would overflow Q4.28: |zr| or |zi| > 2 already
				 * means escape, so test that before squaring */
				if (zr > FX_TWO || zr < -FX_TWO || zi > FX_TWO || zi < -FX_TWO)
					break;
				int32_t zr2 = (int32_t)(((int64_t)zr * zr) >> FRAC);
				int32_t zi2 = (int32_t)(((int64_t)zi * zi) >> FRAC);
				/* both squares are <= 4 here, so the sum (<= 8)
				 * fits unsigned Q4.28 */
				if ((uint32_t)zr2 + (uint32_t)zi2 > FX_FOUR)
					break;
				zi = (int32_t)(((int64_t)zr * zi) >> (FRAC - 1)) + ci;
				zr = zr2 - zi2 + cr;
			}
			iters[py][px] = n;
			if (n < limit) {
				if (n < nmin) nmin = n;
				if (n > nmax) nmax = n;
			}
		}
	}

	/* square root spreads the many low counts and squeezes the few high
	 * ones near the set, which is where the eye wants detail */
	int span = nmax - nmin;
	for (int px = 0; px < LED_COLS; px++) {
		uint8_t col[LED_ROWS];
		for (int py = 0; py < LED_ROWS; py++) {
			int n = iters[py][px];
			int level = 0;
			if (n < limit) {
				int idx = 0;
				if (span > 0) {
					/* isqrt of a 0..65535 fraction, scaled to 0..PAL_LEN-1 */
					uint32_t f = (uint32_t)(n - nmin) * 65535u / span;
					uint32_t r = 0;
					for (uint32_t bit = 1u << 15; bit; bit >>= 1)
						if ((r + bit) * (r + bit) <= f)
							r += bit;
					idx = (int)(r * (PAL_LEN - 1) / 255);
				}
				level = palette[(idx + pal_phase) % PAL_LEN];
			}
			col[py] = level;
		}
		vis_put_column(px, col, LED_ROWS);
	}
	grey_active = 1;
}

static void advance(void)
{
	if (!zooming_out) {
		step = (int32_t)((int64_t)step * ZOOM_IN_NUM / ZOOM_IN_DEN);
		if (step <= STEP_MIN)
			zooming_out = 1;
	} else {
		step = (int32_t)((int64_t)step * ZOOM_OUT_NUM / ZOOM_OUT_DEN);
		if (step >= STEP_START) {
			step = STEP_START;
			zooming_out = 0;
			spot_idx = (spot_idx + 1) % SPOT_COUNT;
		}
	}
	pal_phase = (pal_phase + PAL_LEN - 1) % PAL_LEN;
}

/* driven by the demos runner (one TMOS task for all visuals: the BLE
 * library only has room for a few tasks) */
void mandel_begin(void)
{
	step = STEP_START;
	zooming_out = 0;
	pal_phase = 0;
}

void mandel_frame(void)
{
	render();
	advance();
}

_Static_assert(LED_ROWS * LED_COLS <= VIS_MEM_SIZE, "mandel iters");
