/* The startup animation, "sixteen voices": sixteen beams of light, one per grey
 * level, drift about on their own, glide to their places and lock into an even
 * gradient. A flash, and 4-BIT stands on it, fully lit with a dark outline.
 *
 * Everything is worked out from the time, so a badge that is busy skips
 * pictures instead of playing slower. Positions are in 1/256 pixel, light and
 * shares of a whole in 0-256, angles in 1/65536 turn. */
#include <stdint.h>

#include "startup.h"
#include "demos.h"
#include "demos_tables.h"
#include "leddrv.h"

#define W	LED_COLS
#define H	LED_ROWS
#define BEAMS	16

/* when things happen, ms */
#define RISE_END	700	/* the beams have faded in */
#define GLIDE_START	900
#define GLIDE_END	2050
#define LOCK_START	1750	/* the beams turn into the gradient */
#define LOCK_END	2150
#define FLASH		2500	/* until then the gradient stands alone */
#define END		3700

/* '#' lit, ' ' dark, '.' the gradient */
static const char word[H][W + 1] = {
	"............................................",
	"...        .......        .    .        ....",
	"... ##  ## ....... #####  . ## . ###### ....",
	"... ##  ## ....... ##  ## . ## . ###### ....",
	"... ##  ## .     . ##  ## . ## .   ##   ....",
	"... ###### . ### . #####  . ## ... ## ......",
	"... ###### .     . ##  ## . ## ... ## ......",
	"...     ## ....... ##  ## . ## ... ## ......",
	"....... ## ....... #####  . ## ... ## ......",
	".......    .......        .    ...    ......",
	"............................................",
};

static const struct {
	uint16_t x;	/* where it drifts about */
	uint16_t phase;
	uint16_t speed;	/* in 1/16 of an angle step per ms */
} beam[BEAMS] = {
	{     1, 60313,   158 },
	{  2372, 47776,   207 },
	{  3709, 49262,   251 },
	{  6115, 44838,   227 },
	{  9200, 15852,   175 },
	{  7974, 45724,   111 },
	{  7704, 30648,   285 },
	{  9095,  8046,   203 },
	{ 10399, 45099,   229 },
	{  6504, 59738,   282 },
	{  4193, 21969,   268 },
	{  3742,  9994,   160 },
	{  4826, 19315,   288 },
	{  6278, 47769,   276 },
	{   660, 17914,   212 },
	{  5731, 27606,   139 },
};

/* a beam's light, 0-255, by the distance from its middle in 1/16 of its width */
static const uint8_t bell[] = {
	255, 255, 253, 251, 247, 243, 238, 232, 225, 218, 210, 201, 192, 183,
	174, 164, 155, 145, 135, 126, 117, 108, 99, 91, 83, 75, 68, 61,
	55, 49, 44, 39, 35, 30, 27, 23, 20, 18, 15, 13, 11, 10,
	8, 7, 6, 5, 4, 3, 3, 2, 2, 2, 1, 1, 1, 1,
};

/* the flash dying away, one step per 32 ms */
static const uint8_t flash[] = {
	255, 210, 174, 143, 118, 98, 81, 67, 55, 45, 37, 31, 25, 21, 17, 14,
	12, 10, 8, 7, 5, 5, 4, 3, 3, 2, 2, 1, 1, 1, 1, 1,
};

/* -32512..32512, in between the table's steps too: a beam moves by less */
static int wave(uint32_t angle)
{
	int i = angle >> 8 & 255, a = sin8[i], b = sin8[(i + 1) & 255];
	return a * 256 + (b - a) * (int)(angle & 255);
}

/* 0 before a, 256 after b, slow at both ends */
static int smooth(int a, int b, int t)
{
	int k = t <= a ? 0 : t >= b ? 256 : (t - a) * 256 / (b - a);
	return k * k * (768 - 2 * k) >> 16;
}

static int mix(int a, int b, int k)
{
	return a + ((b - a) * k >> 8);
}

/* The picture ms after the start, in the grey planes. 0 = it's over. */
int startup_frame(uint32_t ms)
{
	if (ms >= END)
		return 0;

	int t = ms, glide = smooth(GLIDE_START, GLIDE_END, t);
	int lock = smooth(LOCK_START, LOCK_END, t), rise = smooth(0, RISE_END, t);
	int narrow = mix(16 * 256 * 10 / 11, 16 * 256 * 10 / 15, glide);	/* 1.1 to 1.5 pixels wide */
	int32_t at[BEAMS], lean[BEAMS];
	int light[BEAMS], shine = 0;

	for (int i = 0; i < BEAMS && lock < 256; i++) {
		uint32_t a = ms * beam[i].speed >> 4;
		/* 2.1 and 5 times its speed, 9 and 3 pixels wide */
		int32_t drift = 9 * wave(beam[i].phase + a * 21 / 10)
			+ 3 * wave(2 * beam[i].phase + a * 5);
		int own = (2 * i + 1) * 8;	/* its level, of 256 */
		at[i] = mix(beam[i].x, (2 * i + 1) * 352, glide)
			+ ((drift >> 7) * (256 - glide) >> 8);
		/* one radian a second */
		lean[i] = (wave(beam[i].phase + ms * 10430 / 1000) >> 8) * (256 - glide) >> 8;
		light[i] = mix(90 + own / 2, own, glide);
	}
	if (t >= FLASH) {
		unsigned f = t - FLASH, n = f / 32;
		if (n + 1 < sizeof(flash))
			shine = flash[n] - (flash[n] - flash[n + 1]) * (int)(f % 32) / 32;
	}

	for (int x = 0; x < W; x++) {
		uint8_t level[H];
		int ramp = x * 255 / (W - 1);
		for (int y = 0; y < H; y++) {
			int v = 0;
			if (t >= FLASH) {
				v = word[y][x] == '#' ? 255 : word[y][x] == '.' ? ramp : 0;
				if (v < shine)
					v = shine;
			} else if (lock == 256) {
				v = ramp;
			} else {
				for (int i = 0; i < BEAMS; i++) {
					int d = x * 256 - at[i] - lean[i] * (y - 5);
					unsigned n = (unsigned)(d < 0 ? -d : d) * narrow >> 16;
					if (n < sizeof(bell) && bell[n] * light[i] > v)
						v = bell[n] * light[i];
				}
				v = mix((v >> 8) * rise >> 8, ramp, lock);
			}
			level[y] = (v * 15 + 127) / 255;
		}
		vis_put_column(x, level, H);
	}
	return 1;
}
