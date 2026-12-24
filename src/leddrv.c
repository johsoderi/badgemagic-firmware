#include "leddrv.h"

#define LED_PINCOUNT (23)

static uint32_t g_pindrive_strong;

typedef enum {
	FLOATING,
	LOW,
	HIGH,
} tristate_t;

typedef struct pinbank {
	volatile uint8_t *base;

	uint32_t bankpins_mask;

	uint32_t out_val;
	uint32_t dir_val;
	uint32_t drv_val;
} pinbank_t;

typedef struct pindesc {
	pinbank_t *bank;
	uint32_t pin_mask;
} pindesc_t;

static struct pinbanks {
	pinbank_t A;
	pinbank_t B;
} g_PinBanks;


__HIGH_CODE
static void gpio_pin_set(const pindesc_t *desc, tristate_t state)
{
	switch(state) {
	case FLOATING:
		desc->bank->dir_val &= ~desc->pin_mask;
		break;
	case HIGH:
		desc->bank->dir_val |= desc->pin_mask;
		desc->bank->out_val |= desc->pin_mask;
		break;
	default:
		desc->bank->dir_val |= desc->pin_mask;
		desc->bank->out_val &= ~desc->pin_mask;
	}
}

__HIGH_CODE
static void gpio_bank_tristate(pinbank_t *bank)
{
	volatile uint32_t *out = (volatile uint32_t *)(bank->base + GPIO_OUT);
	volatile uint32_t *drv = (volatile uint32_t *)(bank->base + GPIO_PD_DRV);
	volatile uint32_t *dir = (volatile uint32_t *)(bank->base + GPIO_DIR);
	uint32_t bankpins_mask;

	// Get state for pins we do NOT control
	bankpins_mask = bank->bankpins_mask;
	bank->out_val =
		(bank->out_val & bankpins_mask) | (*out & ~bankpins_mask);
	bank->dir_val =
		(bank->dir_val & bankpins_mask) | (*dir & ~bankpins_mask);
	bank->drv_val =
		(g_pindrive_strong & bank->dir_val & bankpins_mask) | (*drv & ~bankpins_mask);

	// ... and tristate pins, we DO control
	*dir = (bank->dir_val & ~bankpins_mask);
}

__HIGH_CODE
static void gpio_bank_apply(pinbank_t *bank)
{
	volatile uint32_t *out = (volatile uint32_t *)(bank->base + GPIO_OUT);
	volatile uint32_t *drv = (volatile uint32_t *)(bank->base + GPIO_PD_DRV);
	volatile uint32_t *dir = (volatile uint32_t *)(bank->base + GPIO_DIR);

	*out = bank->out_val;
	*drv = bank->drv_val;
	*dir = bank->dir_val;
}

#define GPIO_APPLY_ALL() do { \
	gpio_bank_tristate(&g_PinBanks.A); \
	gpio_bank_tristate(&g_PinBanks.B); \
	gpio_bank_apply(&g_PinBanks.A); \
	gpio_bank_apply(&g_PinBanks.B); \
} while (0)


#define PINDESC(bank_, pinnr_) { \
	&g_PinBanks.bank_ , \
	GPIO_Pin_##pinnr_ \
}

static const pindesc_t led_pins[LED_PINCOUNT] = {
	PINDESC(A, 15), // A
	PINDESC(B, 18), // B
	PINDESC(B, 0),  // C
	PINDESC(B, 7),  // D
	PINDESC(A, 12), // E
	PINDESC(A, 10), // F
	PINDESC(A, 11), // G
	PINDESC(B, 9),  // H
	PINDESC(B, 8),  // I
#ifdef HARDWARE_REV3
	PINDESC(B, 17), // J
#else
	PINDESC(B, 15), // J
#endif
#ifdef HARDWARE_REV3
	PINDESC(B, 16), // K
#else
	PINDESC(B, 14), // K
#endif
	PINDESC(B, 13), // L
	PINDESC(B, 12), // M
	PINDESC(B, 5),  // N
	PINDESC(A, 4),  // O
	PINDESC(B, 3),  // P
	PINDESC(B, 4),  // Q
	PINDESC(B, 2),  // R
	PINDESC(B, 1),  // S
#if defined(HARDWARE_REV3) || defined(LED_T_PB6)  // LED_T_PB6: REV2 boards with only T moved
	PINDESC(B, 6), // T
#else
	PINDESC(B, 23), // T
#endif
	PINDESC(B, 21), // U
	PINDESC(B, 20), // V
	PINDESC(B, 19), // W
};

void led_init()
{
	int i;

	g_PinBanks.A.base = BA_PA;
	g_PinBanks.B.base = BA_PB;
	for (i = 0; i < LED_PINCOUNT; i++) {
		led_pins[i].bank->bankpins_mask |= led_pins[i].pin_mask;
	}
}

volatile int leds_paused;

void leds_pause()
{
	leds_paused = 1;	/* first, so the timer can't light a column again */
	leds_releaseall();
}

void leds_resume()
{
	leds_paused = 0;
}

__HIGH_CODE
void leds_releaseall() {
	for (int i=0; i<LED_PINCOUNT; i++)
		gpio_pin_set(led_pins + i, FLOATING);
	g_pindrive_strong = 0x00000000;
	GPIO_APPLY_ALL();
}

//applies the calculated output and direction states to both banks
__HIGH_CODE
static inline void led_apply_bank_states(uint32_t out_A, uint32_t dir_A, uint32_t out_B, uint32_t dir_B)
{
	gpio_bank_tristate(&g_PinBanks.A);
	gpio_bank_tristate(&g_PinBanks.B);

	g_PinBanks.A.out_val = (g_PinBanks.A.out_val & ~g_PinBanks.A.bankpins_mask) | out_A;
	g_PinBanks.A.dir_val = (g_PinBanks.A.dir_val & ~g_PinBanks.A.bankpins_mask) | dir_A;
	g_PinBanks.A.drv_val = (g_PinBanks.A.drv_val & ~g_PinBanks.A.bankpins_mask) | (g_pindrive_strong & dir_A);

	g_PinBanks.B.out_val = (g_PinBanks.B.out_val & ~g_PinBanks.B.bankpins_mask) | out_B;
	g_PinBanks.B.dir_val = (g_PinBanks.B.dir_val & ~g_PinBanks.B.bankpins_mask) | dir_B;
	g_PinBanks.B.drv_val = (g_PinBanks.B.drv_val & ~g_PinBanks.B.bankpins_mask) | (g_pindrive_strong & dir_B);

	gpio_bank_apply(&g_PinBanks.A);
	gpio_bank_apply(&g_PinBanks.B);
}

__HIGH_CODE
static void led_write2dcol_raw(int dcol, uint32_t val)
{
	int on_count;
	uint32_t out_A = 0, dir_A = 0;
	uint32_t out_B = 0, dir_B = 0;

	if (led_pins[dcol].bank == &g_PinBanks.A) {
		dir_A |= led_pins[dcol].pin_mask;
		out_A |= led_pins[dcol].pin_mask;
	} else {
		dir_B |= led_pins[dcol].pin_mask;
		out_B |= led_pins[dcol].pin_mask;
	}

	on_count = 0;
	for (int i=0; i<LED_PINCOUNT; i++) {
		if (i == dcol) continue;
		if (val & 0x01) {
			on_count++;
			if (led_pins[i].bank == &g_PinBanks.A) {
				dir_A |= led_pins[i].pin_mask;
			} else {
				dir_B |= led_pins[i].pin_mask;
			}
		}
		val >>= 1;
	}

	g_pindrive_strong = 0x00000000;
	if (on_count > 5)
		g_pindrive_strong = 0xFFFFFFFF;

	led_apply_bank_states(out_A, dir_A, out_B, dir_B);
}

__HIGH_CODE
static uint32_t combine_cols(uint16_t col1_val, uint16_t col2_val)
{
	uint32_t dval = 0;
	dval |= ((col1_val & 0x01) << (LED_ROWS*2));
	dval |= ((col2_val & 0x01) << (LED_ROWS*2+1));
	for (int i=0; i<LED_ROWS; i++) {
		col1_val >>= 1;
		col2_val >>= 1;

		dval >>= 2;
		dval |= ((col1_val & 0x01) << (LED_ROWS*2));
		dval |= ((col2_val & 0x01) << (LED_ROWS*2+1));
	}
	return dval;
}

__HIGH_CODE
void led_write2dcol(int dcol, uint16_t col1_val, uint16_t col2_val)
{
	// first leds in first two columns are switched
	if (dcol == 0) {
		uint16_t b1 = col1_val & 0x01;
		uint16_t b2 = col2_val & 0x01;
		col1_val = (col1_val & 0xFFFE) | b2;
		col2_val = (col2_val & 0xFFFE) | b1;
	}
	led_write2dcol_raw(dcol, combine_cols(col1_val, col2_val));
}

void led_write2row_raw(int row, int which_half, uint32_t val)
{
	int on_count;
	uint32_t out_A = 0, dir_A = 0;
	uint32_t out_B = 0, dir_B = 0;

	row = row*2 + (which_half != 0);

	if (led_pins[row].bank == &g_PinBanks.A) {
		dir_A |= led_pins[row].pin_mask;
	} else {
		dir_B |= led_pins[row].pin_mask;
	}

	on_count = 0;
	for (int i=0; i<LED_PINCOUNT; i++) {
		if (i == row) continue;
		if (val & 0x01) {
			on_count++;
			if (led_pins[i].bank == &g_PinBanks.A) {
				dir_A |= led_pins[i].pin_mask;
				out_A |= led_pins[i].pin_mask;
			} else {
				dir_B |= led_pins[i].pin_mask;
				out_B |= led_pins[i].pin_mask;
			}
		}
		val >>= 1;
	}

	g_pindrive_strong = 0x00000000;
	if (on_count > 5)
		g_pindrive_strong = 0xFFFFFFFF;

	led_apply_bank_states(out_A, dir_A, out_B, dir_B);
}

/* --- 16 levels with even light -------------------------------------------
 *
 * The LEDs that are lit together (a double column, up to 22) share one pin and
 * its current, so the fewer they are, the more light each one gets: measured
 * from a film of a B1144C_240525, 2.6 times as much with 6 lit as with 22, and
 * a jump at 6, where the strong drive takes over. Here they are lit for a
 * shorter time instead: gain[] is that light, in 1/64. GREY_BRIGHTER takes back
 * only half of it (its square root), for more light in thin shapes.
 *
 * Every level is a time of 0-127 units (codes[]), shown as 7 pulses of 1, 2, 4
 * ... 64 units. The short ones are timed inside the interrupt, the long ones
 * by the timer, and the rest of the double column's 0.5 ms is dark, so the
 * picture's brightness doesn't depend on what else is lit. */
#define PULSES		7
#define SLOT		(FREQ_SYS / 2000)	/* a double column: 0.5 ms */
#define SHORT_PULSE	400	/* shorter ones are timed in the interrupt */
#define MIN_DARK	1500

#define NOW()		R32_TMR0_COUNT

/* level L -> 127 * (L/15)^2.2, but never dark: even steps for the eye */
static const uint8_t codes[16] = {
	0, 1, 2, 4, 7, 11, 17, 24, 32, 41, 52, 64, 78, 93, 109, 127
};
static const uint8_t unit[BRIGHTNESS_LEVELS] = { 54, 94, 147, 200 };	/* clocks */
static const uint8_t gain[2][23] = {
	{ 64, 179, 115, 86, 75, 64, 166, 154, 144, 131, 123, 115, 106, 98, 93,
	  87, 84, 79, 75, 72, 69, 67, 64 },
	{ 64, 107, 86, 74, 69, 64, 103, 99, 96, 92, 89, 86, 82, 79, 77,
	  75, 73, 71, 69, 68, 66, 65, 64 },
};

/* the pins A-W as bits of port A and port B, four at a time */
#ifdef HARDWARE_REV3
#define JB (1 << 17)
#define KB (1 << 16)
#else
#define JB (1 << 15)
#define KB (1 << 14)
#endif
#if defined(HARDWARE_REV3) || defined(LED_T_PB6)
#define TB (1 << 6)
#else
#define TB (1 << 23)
#endif
#define N1(i, a, b, c, d) (((i) & 1 ? (a) : 0) | ((i) & 2 ? (b) : 0) | ((i) & 4 ? (c) : 0) | ((i) & 8 ? (d) : 0))
#define N4(i, a, b, c, d) N1(i, a, b, c, d), N1(i + 1, a, b, c, d), N1(i + 2, a, b, c, d), N1(i + 3, a, b, c, d)
#define NIB(a, b, c, d) { N4(0, a, b, c, d), N4(4, a, b, c, d), N4(8, a, b, c, d), N4(12, a, b, c, d) }
static const uint16_t pins_a[6][16] = {
	NIB(1 << 15, 0, 0, 0), NIB(1 << 12, 1 << 10, 1 << 11, 0), NIB(0, 0, 0, 0),
	NIB(0, 0, 1 << 4, 0), NIB(0, 0, 0, 0), NIB(0, 0, 0, 0),
};
static const uint32_t pins_b[6][16] = {
	NIB(0, 1 << 18, 1 << 0, 1 << 7), NIB(0, 0, 0, 1 << 9), NIB(1 << 8, JB, KB, 1 << 13),
	NIB(1 << 12, 1 << 5, 0, 1 << 3), NIB(1 << 4, 1 << 2, 1 << 1, TB), NIB(1 << 21, 1 << 20, 1 << 19, 0),
};
#define ALL_A	((1 << 15) | (1 << 12) | (1 << 10) | (1 << 11) | (1 << 4))
#define ALL_B	((1 << 18) | (1 << 0) | (1 << 7) | (1 << 9) | (1 << 8) | JB | KB \
		| (1 << 13) | (1 << 12) | (1 << 5) | (1 << 3) | (1 << 4) | (1 << 2) \
		| (1 << 1) | TB | (1 << 21) | (1 << 20) | (1 << 19))

static struct pulse {
	uint32_t b;	/* pins to drive */
	uint16_t a;
	uint16_t on;	/* clocks; 0 = nothing lit */
	uint8_t strong;
} pulses[PULSES];
static volatile uint16_t shown[4][LED_COLS] __attribute__((aligned(4)));	/* the frame being shown */
static uint32_t shapes[PULSES];	/* the LEDs in each pulse of the next one */
/* What the code itself adds to a long and a short pulse, in clocks. Measured
 * all the time, and followed one clock at a time: a single late one says little. */
static uint16_t lag, slip;
static uint32_t high_b;	/* the double column's own pin, the only high one */
static uint16_t high_a;

__HIGH_CODE
static void pulse_off(void)
{
	R32_PA_DIR &= ~ALL_A;
	R32_PB_DIR &= ~ALL_B;
	R32_PA_PD_DRV &= ~ALL_A;
	R32_PB_PD_DRV &= ~ALL_B;
}

__HIGH_CODE
static uint32_t pulse_on(const struct pulse *p)
{
	if (p->strong) {
		R32_PA_PD_DRV |= p->a;
		R32_PB_PD_DRV |= p->b;
	}
	uint32_t da = R32_PA_DIR | p->a, db = R32_PB_DIR | p->b;
	R32_PA_DIR = da;
	R32_PB_DIR = db;
	return NOW();
}

__HIGH_CODE
static void pulse_short(const struct pulse *p)
{
	if (!p->on)
		return;
	uint32_t t = pulse_on(p);
	/* The count is a way out whatever the timer does: waiting for ever here
	 * leaves the LEDs on at full power, with every button dead. */
	for (int i = p->on; i > 0 && NOW() - t + slip < p->on; i--)
		;
	pulse_off();
	int over = NOW() - t - p->on;
	if (over > 0 && slip < p->on)
		slip++;
	else if (over < 0 && slip)
		slip--;
}

/* When this step ends. Never a moment that has passed: the timer would go on
 * for a second, with the LEDs as they are. */
__HIGH_CODE
static uint32_t ends_at(uint32_t end)
{
	uint32_t soonest = NOW() + 100;
	if ((int32_t)(end - soonest) < 0)
		end = soonest;
	R32_TMR0_CNT_END = end;
	return end;
}

/* Light a pulse until the timer ends. Returns when that is. */
__HIGH_CODE
static uint32_t pulse_long(const struct pulse *p)
{
	if (p->on < SHORT_PULSE) {
		pulse_short(p);
		return ends_at(NOW() + SHORT_PULSE / 2);
	}
	return ends_at(pulse_on(p) + p->on - lag);
}

/* 11 rows of two columns -> 22 bits, row by row */
__HIGH_CODE
static uint32_t spread(uint32_t v)
{
	v &= 0x7ff;
	v = (v | v << 8) & 0x00ff00ff;
	v = (v | v << 4) & 0x0f0f0f0f;
	v = (v | v << 2) & 0x33333333;
	return (v | v << 1) & 0x55555555;
}

/* levels -> which LEDs are in which pulse */
__HIGH_CODE
static void shapes_make(int dcol)
{
	uint32_t in[4], low = (1u << dcol) - 1, any = 0;

	for (int p = 0; p < 4; p++) {
		uint32_t v = spread(shown[p][dcol * 2]) | spread(shown[p][dcol * 2 + 1]) << 1;
		if (dcol == 0)	/* the first two LEDs are swapped */
			v = (v & ~3u) | (v >> 1 & 1) | (v & 1) << 1;
		in[p] = (v & low) | (v & ~low) << 1;	/* no LED on its own pin */
		any |= v;
	}
	for (int p = 0; p < PULSES; p++)
		shapes[p] = 0;
	if (!any)
		return;
	for (int l = 1; l < 16; l++) {
		uint32_t m = (l & 1 ? in[0] : ~in[0]) & (l & 2 ? in[1] : ~in[1])
			& (l & 4 ? in[2] : ~in[2]) & (l & 8 ? in[3] : ~in[3]);
		if (!m)
			continue;
		for (int p = 0, c = codes[l]; c; p++, c >>= 1)
			if (c & 1)
				shapes[p] |= m;
	}
}

/* -> pins and times */
__HIGH_CODE
static void pulses_make(int dcol, int brightness, int brighter)
{
	static const uint8_t ones[16] = { 0, 1, 1, 2, 1, 2, 2, 3, 1, 2, 2, 3, 2, 3, 3, 4 };
	uint32_t u = unit[brightness & (BRIGHTNESS_LEVELS - 1)] << 6;

	high_a = pins_a[dcol >> 2][1 << (dcol & 3)];
	high_b = pins_b[dcol >> 2][1 << (dcol & 3)];
	for (int p = 0; p < PULSES; p++, u <<= 1) {
		uint32_t v = shapes[p], a = high_a, b = high_b;
		int n = 0;
		for (int i = 0; v; i++, v >>= 4) {
			a |= pins_a[i][v & 15];
			b |= pins_b[i][v & 15];
			n += ones[v & 15];
		}
		pulses[p].a = a;
		pulses[p].b = b;
		pulses[p].strong = n > 5;
		pulses[p].on = n ? u / gain[brighter][n] : 0;
	}
}

/* One step of the grey picture, from the timer interrupt. start: the first one
 * after something else was showing. level: 0 = pic is 4 bit planes, else it is
 * one, and its LEDs get this level. */
__HIGH_CODE
void grey_step(volatile uint16_t (*pic)[LED_COLS], int level, int brightness, int brighter, int start, int jitter)
{
	static uint8_t dcol, step;
	static uint32_t spent;
	uint32_t end, now;

	pulse_off();
	now = NOW();
	/* the counter starts again at its end: not while pulses are timed with it */
	R32_TMR0_CNT_END = 1 << 20;
	if (start) {
		dcol = LED_COLS / 2 - 1;
		step = 4;
		spent = 0;
	} else if (step) {
		lag += (now > lag) - (now < lag);
	}
	switch (step) {
	case 0:
		R32_PA_OUT = (R32_PA_OUT & ~ALL_A) | high_a;
		R32_PB_OUT = (R32_PB_OUT & ~ALL_B) | high_b;
		pulse_short(&pulses[0]);
		pulse_short(&pulses[1]);
		end = pulse_long(&pulses[3]);
		break;
	case 1:
		pulse_short(&pulses[2]);
		end = pulse_long(&pulses[4]);
		break;
	case 2:
		end = pulse_long(&pulses[5]);
		break;
	case 3:
		end = pulse_long(&pulses[6]);
		break;
	default:	/* dark for the rest: the next double column is made ready, in
			 * two steps, to let the radio and USB in between */
		end = SLOT + jitter - spent;
		if (spent + MIN_DARK > SLOT)
			end = MIN_DARK;
		if (step == 4)
			end /= 2;
		end = ends_at(end);
		if (step == 5) {
			pulses_make(dcol, brightness, brighter);
			step = 0;
			spent = 0;
			return;
		}
		if (++dcol >= LED_COLS / 2) {
			const volatile uint32_t *from = (const volatile uint32_t *)pic;
			dcol = 0;
			for (int p = 0; p < 4; p++) {
				uint32_t mask = !level || level >> p & 1 ? ~0u : 0;
				volatile uint32_t *to = (volatile uint32_t *)shown[p];
				for (int c = 0; c < LED_COLS / 2; c++)
					to[c] = from[c] & mask;
				if (!level)
					from += LED_COLS / 2;
			}
		}
		shapes_make(dcol);
	}
	spent += end;
	step++;
}
