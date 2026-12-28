/* Power is plugged in: light floods in from the left, washes away what was on,
 * sloshes, and settles at the battery's level, with the percentage on it. Then
 * what was on comes back, from the middle.
 *
 * It has a picture of its own, fb_plug, that the LED interrupt shows instead of
 * the others while plug_on is set. So everything else carries on under it and
 * doesn't know; only the games wait. Worked out from the time, like startup.c:
 * places are in 1/256 pixel, light in 0-255, angles in 1/256 turn. */
#include "CH58xBLE_LIB.h"

#include "plug.h"
#include "config.h"
#include "demos.h"
#include "leddrv.h"
#include "power.h"
#include "rtc.h"
#include "CH58x_common.h"

#define W	LED_COLS
#define H	LED_ROWS

volatile int plug_on;
volatile uint16_t fb_plug[4][W] __attribute__((aligned(4)));

/* ---- the picture */

#define SURGE		450	/* ms: the wave reaches the other end */
#define NUM_START	650	/* the number comes, and counts */
#define NUM_END		1350
#define BACK_START	3100
#define END		3450

/* 256 * e^(-t / tau) */
static int decay(int t, int tau)
{
	int q = t * 369 / tau, n = q >> 8;
	return n > 15 ? 0 : (512 - (q & 255)) >> 1 >> n;
}

/* 0 to 256 from a to b, slower at both ends */
static int ease(int t, int a, int b)
{
	int u = t <= a ? 0 : t >= b ? 256 : (t - a) * 256 / (b - a);
	return u * u * (768 - 2 * u) >> 16;
}

/* 0-9 and %, 5 x 7 */
static const uint8_t digit[11][7] = {
	{ 14, 27, 27, 27, 27, 27, 14 }, { 6, 14, 6, 6, 6, 6, 15 },
	{ 14, 27, 3, 6, 12, 24, 31 }, { 30, 3, 3, 14, 3, 3, 30 },
	{ 3, 7, 15, 27, 31, 3, 3 }, { 31, 24, 30, 3, 3, 27, 14 },
	{ 14, 24, 24, 30, 27, 27, 14 }, { 31, 3, 3, 6, 6, 12, 12 },
	{ 14, 27, 27, 14, 27, 27, 14 }, { 14, 27, 27, 15, 3, 3, 14 },
	{ 25, 27, 2, 4, 8, 27, 19 },
};

/* the number's columns, bit y = row y */
static void number(int n, uint16_t *col)
{
	uint8_t c[4];
	int len = 0;
	if (n >= 100)
		c[len++] = 1;
	if (n >= 10)
		c[len++] = n / 10 % 10;
	c[len++] = n % 10;
	c[len++] = 10;
	for (int i = 0; i < len; i++)
		for (int x = 0; x < 5; x++)
			for (int y = 0; y < 7; y++)
				if (digit[c[i]][y] >> (4 - x) & 1)
					col[W / 2 - 3 * len + 6 * i + x + (len < 4)] |= 4 << y;
}

/* the picture t ms after the start; 0: it's over */
int plug_frame(int t, int percent)
{
	int edge[H], full = (W + 7) * 256, level = percent * W * 256 / 100;
	int amp = 180 + 7 * decay(t, 650), rush = decay(t, 420) * 140 >> 8;
	int lead, back = ease(t, BACK_START, END) * 25;		/* 1/256 px */
	int num = ease(t, NUM_START, NUM_START + 350);
	uint16_t col[W] = { 0 };

	if (t >= END)
		return 0;
	if (t < SURGE) {
		int u = 256 - t * 256 / SURGE;
		lead = full - (full + 1024) / 256 * (u * u >> 8);
	} else {
		int s = t - SURGE;
		lead = level + (full - level) / 256 * (decay(s, 330) * vis_sin((s * 60 >> 8) + 64) / 127);
	}
	for (int y = 0; y < H; y++) {
		int bow = y < 5 ? 5 - y : y - 5;
		edge[y] = lead + amp * 6 / 10 * vis_sin((y * 22 - (t * 95 >> 8)) & 255) / 127
			+ amp * 35 / 100 * vis_sin((y * 53 + (t * 139 >> 8)) & 255) / 127
			- bow * decay(t, 500) * 14 / 10;
	}
	if (num)
		number(percent * ease(t, NUM_START, NUM_END) >> 8, col);
	for (int x = 0; x < W; x++) {
		uint8_t under[H];
		uint16_t p[4] = { 0 };
		int far = (x < 22 ? 21 - x : x - 22) * 256 + 128;
		shown_column(x, under);
		for (int y = 0; y < H; y++) {
			int v, d = edge[y] - x * 256;
			if (d > 0) {	/* the water, and the foam at its edge */
				v = 77 + rush + 33 * vis_sin((x * 13 - (t * 61 >> 8)
						+ (vis_sin((y * 24 + (t * 35 >> 8)) & 255) >> 2)) & 255) / 127
					+ 20 * vis_sin((y * 45 + x * 8 + (t * 50 >> 8)) & 255) / 127
					+ (d < 2048 ? decay(d, 333) : 0);
			} else {
				v = t < SURGE ? under[y] * 17 : 0;
				if (d > -256 && v < 230 + d * 230 / 256)
					v = 230 + d * 230 / 256;
			}
			if (num) {
				int near = col[x] | (x ? col[x - 1] : 0) | (x < W - 1 ? col[x + 1] : 0);
				if (col[x] >> y & 1)
					v += (255 - v) * num >> 8;
				else if ((near | near << 1 | near >> 1) >> y & 1)
					v = v * (256 - num) >> 8;	/* dark around it */
			}
			v = v < 0 ? 0 : v > 255 ? 255 : v;
			v = (v * 15 + 127) / 255;
			if (far < back)
				v = under[y];
			if (back && back < 24 * 256 && far > back - 256 && far < back + 256 && v < 11)
				v = 11;
			for (int b = 0; b < 4; b++)
				p[b] |= (v >> b & 1) << y;
		}
		for (int b = 0; b < 4; b++)
			fb_plug[b][x] = p[b];
	}
	return 1;
}

/* ---- when */

#define POLL		(100)	/* ms */
#define FRAME		(25)
#define EVT_POLL	(1 << 1)	/* bit 0 is the buttons' */
#define EVT_FRAME	(1 << 2)
#define MS(ms)		((ms) * 1000 / 625)

/* The charger only says that it's charging, and a full battery isn't. But the
 * bus tells more (recorded on a USB-C badge): it's asleep as soon as the cable is
 * out, awake on a computer, and awake with both wires high on a charger that
 * joins them, as many do. A computer that only wakes the bus was there already;
 * one that finds the badge asks. A full battery on a charger that doesn't join
 * the wires can't be noticed. */
#define GONE	7	/* polls without a sign of a cable: it's out. Less: a bad contact */
#define QUIET	50	/* polls with the bus awake and nobody asking: it only woke up */
#define BOOT_MS	3000	/* what's found this soon was there already */
#define SETTLE	300	/* polls without a cable until the battery's voltage has calmed down */
#define CHARGED_MS 120000	/* this long on a cable may have charged it */
#ifndef R8_UDEV_CTRL	/* the tests on the PC have no USB registers */
#define R8_UDEV_CTRL	0
#define RB_UD_DP_PIN	0x20
#define RB_UD_DM_PIN	0x10
#endif
#define WIRES	(RB_UD_DP_PIN | RB_UD_DM_PIN)

static tmosTaskID task = INVALID_TASK_ID;
static uint32_t born, t0;
static uint8_t plugged;
/* The battery without the charger, which makes it read high; -1: not known yet.
 * It goes on sinking for a while when the cable is out. So a cable that's out and
 * in again, and in only for a short time, gives the same number as before. */
static int rest = -1;

void plug_stop(void)
{
	plug_on = 0;
	if (task != INVALID_TASK_ID)
		tmos_stop_task(task, EVT_FRAME);
}

static int battery(void)
{
	int p = batt_raw2percent(rest < 0 ? batt_raw() : rest);
	return p < 0 ? 0 : p;
}

static void poll(void)
{
	static uint8_t charging, joined, computer, awake, asked, fresh;
	static uint16_t out;
	static int sum;		/* 16 x the average of the last 2 s or so */
	static uint32_t in_at;
	uint32_t now = uptime_ms();
	int bus = !usb_asleep(), charge = charging_status();

	/* twice in a row: not just a spike */
	charging = charge ? charging + (charging < 2) : 0;
	joined = bus && (R8_UDEV_CTRL & WIRES) == WIRES ? joined + (joined < 2) : 0;
	computer |= usb_asked != asked;
	asked = usb_asked;

	if (!charge && !bus) {
		awake = 0;
		if (out < SETTLE)
			out++;
		if (out == GONE) {
			plugged = computer = 0;
			fresh = rest < 0 || now - in_at >= CHARGED_MS;
			sum = batt_raw() * 16;
		} else if (out > GONE) {
			sum += batt_raw() - sum / 16;
		}
		if (out == SETTLE || (out >= GONE && fresh))
			rest = sum / 16;
		return;
	}
	if (out >= GONE)
		in_at = now;
	out = 0;
	if (plugged)
		return;
	if (now - born < BOOT_MS || ++awake >= QUIET) {
		plugged = 1;
	} else if (charging == 2 || joined == 2 || computer) {
		plugged = 1;
		if (!plug_on && cfg_plug_shown() && !plug_unwanted()) {
			t0 = now;
			tmos_set_event(task, EVT_FRAME);
		}
	}
}

uint16_t plug_events(uint16_t events)
{
	if (events & EVT_POLL) {
		poll();
		return events ^ EVT_POLL;
	}
	if (events & EVT_FRAME) {
		static uint8_t percent;
		int t = uptime_ms() - t0;
		if (!plug_on)
			percent = battery();
		if (plug_unwanted() || !plug_frame(t, percent)) {
			plug_stop();
		} else {
			plug_on = 1;
			tmos_start_task(task, EVT_FRAME, MS(FRAME));
		}
		return events ^ EVT_FRAME;
	}
	return 0;
}

/* It shares the task of the buttons: there can be 20, and there are */
void plug_init(uint8_t taskid)
{
	born = uptime_ms();
	task = taskid;
	tmos_start_reload_task(task, EVT_POLL, MS(POLL));
}
