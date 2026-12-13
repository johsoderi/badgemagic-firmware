/* Fireplace for the 11x44 badge, in 16 grey levels.
 *
 * The "Doom fire": a heat map with a hot hidden row under the display. Each
 * frame every pixel takes the heat of the one below it, minus a little random
 * cooling, and drifts a column sideways now and then. The fuel row itself
 * varies slowly per column, so the flames come in tongues instead of a wall.
 * A few sparks rise above the flames and fade.
 *
 * Runs until any button is pressed (about 22 fps, driven by demos.c).
 */
#include "fire.h"
#include "demos.h"
#include "leddrv.h"
#include "CH58x_common.h"
#include <string.h>

extern volatile int grey_active;


#define HMAX		96		/* heat scale */
#define COOL_MASK	31		/* cooling per row: 0..31 random */
#define COOL_BIAS	6		/* average ~16 per row: tongues of 5-8 rows */
#define MAX_SPARKS	3
#define FUEL_MIN	(HMAX * 40 / 100)
#define FUEL_MAX	(HMAX * 135 / 100)


/* row LED_ROWS is the hidden fuel row under the display; all of it lives in
 * the scratch buffer shared with the other visuals */
struct spark { int8_t x, y; uint8_t h; };
static uint8_t (*const heat)[LED_COLS] = (uint8_t (*)[LED_COLS])vis_mem;
#define fuel	((uint8_t *)vis_mem + (LED_ROWS + 1) * LED_COLS)
#define sparks	((struct spark *)(fuel + LED_COLS))
_Static_assert((LED_ROWS + 2) * LED_COLS + MAX_SPARKS * sizeof(struct spark)
	       <= VIS_MEM_SIZE, "fire state");

static uint32_t rng = 0x2545F491;

static inline uint32_t rnd(void)
{
	rng ^= rng << 13;
	rng ^= rng >> 17;
	rng ^= rng << 5;
	return rng;
}

/* heat -> grey level, steep at the bottom: LEDs look bright from about
 * half on-time up, so most heat values map to the dim levels */
static uint8_t level_of(int h)
{
	static const uint8_t lut[17] = {
		0, 0, 0, 1, 1, 1, 2, 2, 3, 4, 5, 6, 7, 9, 11, 13, 15
	};
	if (h <= 0)
		return 0;
	if (h >= HMAX)
		return 15;
	return lut[h * 16 / HMAX];
}

static void step_fire(void)
{
	/* fuel: each column wanders between a cool gap (~40%) and an
	 * overheated core (~135%, which saturates the bottom rows) */
	for (int x = 0; x < LED_COLS; x++) {
		int f = fuel[x] + (int)(rnd() % 41) - 20;
		if (f < FUEL_MIN) f = FUEL_MIN;
		if (f > FUEL_MAX) f = FUEL_MAX;
		fuel[x] = f;
		heat[LED_ROWS][x] = f;
	}
	/* smooth the fuel a little so neighbours form tongues together */
	for (int x = 1; x < LED_COLS - 1; x++)
		heat[LED_ROWS][x] = (fuel[x - 1] + 2 * fuel[x] + fuel[x + 1]) / 4;
	/* fuel above HMAX is fine: heat is uint8 and FUEL_MAX < 255 */

	/* propagate upwards, top row first so each row reads the old one below */
	for (int y = 0; y < LED_ROWS; y++) {
		for (int x = 0; x < LED_COLS; x++) {
			uint32_t r = rnd();
			int cool = (int)(r & COOL_MASK) / 3 + COOL_BIAS;
			int dx = (int)((r >> 8) % 3) - 1;	/* -1, 0, +1 */
			int sx = x + dx;
			if (sx < 0) sx = 0;
			if (sx >= LED_COLS) sx = LED_COLS - 1;
			int h = heat[y + 1][sx] - cool;
			heat[y][x] = h > 0 ? h : 0;
		}
	}

	/* sparks: rise one row per frame, wobble, fade */
	for (int i = 0; i < MAX_SPARKS; i++) {
		struct spark *s = &sparks[i];
		if (s->h) {
			s->y--;
			s->x += (int)(rnd() % 3) - 1;
			s->h = s->h > 14 ? s->h - 14 : 0;
			if (s->y < 0 || s->x < 0 || s->x >= LED_COLS)
				s->h = 0;
		} else if ((rnd() & 63) == 0) {
			s->x = rnd() % LED_COLS;
			s->y = LED_ROWS - 4;
			s->h = HMAX;
		}
	}
}

static void render(void)
{
	for (int x = 0; x < LED_COLS; x++) {
		uint8_t col[LED_ROWS];
		for (int y = 0; y < LED_ROWS; y++)
			col[y] = level_of(heat[y][x]);
		for (int i = 0; i < MAX_SPARKS; i++) {
			struct spark *s = &sparks[i];
			if (s->h && s->x == x && s->y >= 0 && s->y < LED_ROWS) {
				uint8_t l = level_of(s->h);
				if (l > col[s->y])
					col[s->y] = l;
			}
		}
		vis_put_column(x, col, LED_ROWS);
	}
	grey_active = 1;
}

/* driven by the demos runner (one TMOS task for all visuals: the BLE
 * library only has room for a few tasks) */
void fire_begin(void)
{
	uint16_t yr, mo, dy, hr, mn, sc;
	RTC_GetTime(&yr, &mo, &dy, &hr, &mn, &sc);
	rng ^= (uint32_t)(hr * 3600 + mn * 60 + sc) * 2654435761u;
	if (!rng)
		rng = 1;

	memset(vis_mem, 0, sizeof(vis_mem));
	for (int x = 0; x < LED_COLS; x++)
		fuel[x] = HMAX * 3 / 4;
	/* let it burn in for a moment so it doesn't start from nothing */
	for (int i = 0; i < LED_ROWS * 2; i++)
		step_fire();
}

void fire_frame(void)
{
	step_fire();
	render();
}
