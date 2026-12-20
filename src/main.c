#include "CH58x_common.h"
#include "CH58x_sys.h"
#include "CH58xBLE_LIB.h"

#include "leddrv.h"
#include "button.h"
#include "bmlist.h"
#include "resource.h"
#include "animation.h"
#include "font.h"
#include "font3x5.h"
#if HW_KEY_COUNT == 4
#include "auxbtn.h"
#endif
#include "game.h"
#include "flappy.h"
#include "pong.h"
#include "mandel.h"
#include "fire.h"
#include "demos.h"

#include "power.h"
#include "data.h"
#include "config.h"
#include "rtc.h"
#include "fontmini.h"
#include "debug.h"

#include "ble/setup.h"
#include "ble/profile.h"

#include "usb/usb.h"
#include "legacyctrl.h"
#include "ngctrl.h"

#define NEXT_STATE(v, min, max) \
				(v)++; \
				if ((v) >= (max)) \
					(v) = (min)

enum MODES {
	MENU = 0,
    NORMAL,
    DOWNLOAD,
    CLOCK,
	GAME,
	POWER_OFF,
    MODES_COUNT,
};

static int menu_cursor=0;
#define MENU_ITEMS_COUNT 8
static const char *menu_labels[] = {
	"Animation",
	"Text",
	"BT-Pairing",
	"Clock Mode",
	"Games",
	"Demos",
	"Security",
	"Off"
};
#define MENU_IDX_ANIMATION 0
#define MENU_IDX_TEXT      1
#define MENU_IDX_BLE       2
#define MENU_IDX_CLOCK     3
#define MENU_IDX_GAMES     4
#define MENU_IDX_DEMOS     5
#define MENU_IDX_SECURITY  6
#define MENU_IDX_OFF       7

#define ANI_BASE_SPEED_T      (200000) // uS
#define ANI_MARQUE_SPEED_T    (100000) // uS
#define ANI_FLASH_SPEED_T     (500000) // uS
#define SCAN_BOOTLD_BTN_SPEED_T         (200000) // uS
#define ANI_SPEED_STRATEGY(speed_level) \
				(ANI_BASE_SPEED_T - ((speed_level) \
				* ANI_BASE_SPEED_T / 8))

#define ANI_NEXT_STEP       (1 << 0)
#define ANI_MARQUE          (1 << 1)
#define ANI_FLASH           (1 << 2)
#define SCAN_BOOTLD_BTN     (1 << 3)
#define BLE_NEXT_STEP       (1 << 4)
#define CLOCK_TICK          (1 << 5)
#define STOPWATCH_TICK  	(1 << 6)
#define BLE_ADV_UPDATE 		(1 << 7)
#define SHOW_SLOT_REQ		(1 << 8)
#define AFTER_RX		(1 << 9)
#define BATT_CHECK		(1 << 10)
#define PERSIST_SAVE		(1 << 11)

/* Low-battery cutoff: every BATT_CHECK_T the battery is read, and after
 * LOW_BATT_COUNT readings in a row under LOW_BATT_MV the badge shows the
 * empty battery for 2 s and switches itself off, like the menu's OFF (the
 * button or plugging in a charger switches it back on). 3.3 V is 0 % on the
 * badge's own scale; under load the cell reads a little lower than at rest.
 * Skipped while charging (the reading is the charger's then) and under
 * LOW_BATT_NO_CELL_MV, which is no cell at all, e.g. running on USB with the
 * battery unplugged. The first check is BATT_CHECK_T after boot, so a badge
 * woken on an empty cell stays up long enough to plug in or flash. */
#define LOW_BATT_MV		3300
#define LOW_BATT_NO_CELL_MV	2500
#define LOW_BATT_COUNT		3
#define BATT_CHECK_T		(30000000) // uS

/* LED tick: 8 kHz, 88 ticks per frame. Every BLE connection interval is a
 * multiple of 1.25 ms = exactly 10 ticks, so the radio events land on the
 * same LED phase and only drift by the crystal difference between badge and
 * PC (tens of ppm). Whenever they drifted across the LED switching, the link
 * lost packets for seconds: BLE throughput "breathed" with a 13-19 s period
 * per badge and long links dropped. Dithering each tick by up to +-2 %
 * spreads the radio events over all LED phases instead. */
#define LED_TICK		((FREQ_SYS / 4000) / 2)
#define LED_TICK_DITHER	150

typedef enum {
    SW_STOPPED,
    SW_RUNNING,
} sw_state_t;

static sw_state_t sw_state = SW_STOPPED;
static uint32_t sw_centiseconds = 0;

static tmosTaskID common_taskid = INVALID_TASK_ID ;

volatile uint16_t fb[LED_COLS] = {0};
/* The LED ISR shows fb_show, a copy of fb taken at the start of each frame.
 * Redraws clear fb and then draw into it; if the ISR caught a column pair in
 * between, the 1-2 pixels drawn so far got the whole column's current and
 * flashed bright. fb_clear() sets fb_lock, the main loop drops it after each
 * TMOS pass, and the ISR only takes a new copy while it is unlocked. */
static volatile uint16_t fb_show[LED_COLS];
volatile int fb_lock;

/* Greyscale streaming (16 levels).
 * Each double column already owns 4 timer ticks per frame. In grey mode those
 * 4 ticks get binary-weighted lengths 1:2:4:8 (same total, so the panel still
 * refreshes at ~91 Hz) and tick p shows bit plane p of the picture:
 * fb_grey[p][col] holds bit p of every pixel in that column (bit 0 = top row).
 * A pixel of level L (0..15) is therefore lit for L/15 of its slot. */
#define GREY_UNIT	((4 * LED_TICK) / 15)
/* Writing R32_TMR0_CNT_END inside the ISR sets the length of the period that
 * has just started, not the next one: measured on a B1144C_240525 badge, where
 * the "next period" assumption turned a 16-step gradient into two 8-step
 * ramps (planes 0-2 got weights 2,4,8 and plane 3 got 1). */
#ifndef GREY_CNT_END_IMMEDIATE
#define GREY_CNT_END_IMMEDIATE 1
#endif
volatile uint16_t fb_grey[4][LED_COLS];

/* Grey mode uses all 4 ticks of a column for the 16 levels, so it can't dim
 * by shortening ticks like normal mode. Instead every stored level is mapped
 * through grey_lut[]: brightness 3 keeps 0..15, lower settings squeeze the
 * levels into 0..11, 0..7 or 0..4. A lit pixel never drops to 0. */
uint8_t grey_lut[16] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };

void grey_lut_update(void)
{
	static const uint8_t top[BRIGHTNESS_LEVELS] = { 4, 7, 11, 15 };
	int m = top[badge_cfg.led_brightness & (BRIGHTNESS_LEVELS - 1)];
	grey_lut[0] = 0;
	for (int l = 1; l < 16; l++) {
		int v = (l * m + 7) / 15;
		grey_lut[l] = v < 1 ? 1 : v;
	}
}
static volatile uint16_t fb_grey_show[4][LED_COLS];
volatile int grey_active;

static inline void fb_clear(void)
{
	fb_lock = 1;
	memset((void *)fb, 0, sizeof(fb));
}
/* 0 = hold the current bank; KEY2 (bm_transition) steps/toggles. */
volatile int mode, is_play_sequentially = 0;
static int clock_active = 0;
static int sw_screen = 0;	/* stopwatch screen is showing */
volatile int in_charging_screen;	/* boot not finished yet, BLE not started */
int streaming_enabled;

__HIGH_CODE

static void mode_setup_normal();
static void boot_last_mode();
static void persist_load();
static void low_batt_off();
static void show_slot_now();
static void after_rx();
static void disp_clock();
static void disp_menu();
static void menu_up();
static void menu_down();
static void enter_clock_submenu();
static void disp_stopwatch();
void return_to_menu();
static void enter_games_submenu(void);
static void enter_demos_submenu(void);
static void enter_text_submenu(void);
static void enter_security_submenu();
static void bt_pairing_bypass();

__HIGH_CODE
static void bm_transition()
{
	/* Step one bank per press and wrap. Upstream re-armed auto-cycling on
	 * wrap-around, which made the banks start switching by themselves. */
	bmlist_current()->anim_step = 0;
	bmlist_gonext();
}
void play_splash(xbm_t *xbm, int col, int row, int spT)
{
	while (ani_xbm_scrollup_pad(xbm, 11, 11, 11, fb, 0, 0) != 0) {
		DelayMs(spT);
	}
}

/* Bit i set = slot i holds something and is in the list. Kept here so the
 * show-slot command (USB ISR) never has to read the EEPROM itself. */
static volatile uint8_t slots_loaded;

void load_bmlist()
{
	data_legacy_t header;
	uint8_t loaded = 0;
	data_get_header(&header);
	if (memcmp(header.header, "wang", 5)) {
		slots_loaded = 0;
		return; // There is no bitmap stored in flash
	}

	bm_t *curr_bm = bmlist_current();

	for (int i=0; i<8; i++) {
		bm_t *bm = flash2newbm(i);
		if (bm == NULL)
			continue;
		bmlist_append(bm);
		loaded |= 1 << i;
	}
	/* Set in one go: a show-slot request (USB ISR) landing mid-reload saw a
	 * half-built mask and called filled slots empty */
	slots_loaded = loaded;
	bmlist_gonext();

	bmlist_drop(curr_bm);
}

static uint16_t common_tasks(tmosTaskID task_id, uint16_t events)
{
	static int marque_step, flash_step;

	if(events & SYS_EVENT_MSG) {
		uint8 *pMsg = tmos_msg_receive(common_taskid);
		if(pMsg != NULL)
		{
			tmos_msg_deallocate(pMsg);
		}
		return (events ^ SYS_EVENT_MSG);
	}

	if(events & ANI_NEXT_STEP) {

		static int (*animations[])(bm_t *bm, uint16_t *fb) = {
			ani_scroll_left,
			ani_scroll_right,
			ani_scroll_up,
			ani_scroll_down,
			ani_fixed,
			ani_animation,
			ani_snowflake,
			ani_picture,
			ani_laser
		};

		bm_t *bm = bmlist_current();
		if (animations[LEGACY_GET_ANIMATION(bm->modes)])
			if (animations[LEGACY_GET_ANIMATION(bm->modes)](bm, fb) == 0
				&& is_play_sequentially) {
				bm->anim_step = 0;
				bmlist_gonext();
			}
		if (bm->is_flash) {
			ani_flash(bm, fb, flash_step);
		}
		if (bm->is_marquee) {
			ani_marque(bm, fb, marque_step);
		}

		uint32_t t = ANI_SPEED_STRATEGY(LEGACY_GET_SPEED(bm->modes));
		tmos_start_task(common_taskid, ANI_NEXT_STEP, t / 625);

		return events ^ ANI_NEXT_STEP;
	}

	if (events & ANI_MARQUE) {
		bm_t *bm = bmlist_current();
		marque_step++;
		if (bm->is_marquee) {
			ani_marque(bm, fb, marque_step);
		}

		return events ^ ANI_MARQUE;
	}

	if (events & SCAN_BOOTLD_BTN) {
		static uint32_t hold;
		hold = isPressed(KEY2) ? hold + 1 : 0;
		if (hold > 10) {
			reset_jump();
		}

		return events ^ SCAN_BOOTLD_BTN;
	}

	if (events & ANI_FLASH) {
		bm_t *bm = bmlist_current();
		flash_step++;

		if (bm->is_flash) {
			ani_flash(bm, fb, flash_step);
		}
		if (bm->is_marquee) {
			ani_marque(bm, fb, marque_step);
		}

		return events ^ ANI_FLASH;
	}

	if (events & BLE_NEXT_STEP) {
		ani_xbm_next_frame(&bluetooth, fb, 10, 0);

		return events ^ BLE_NEXT_STEP;
	}
	
	if (events & CLOCK_TICK) {
		/* keep ticking while streaming, just don't draw over the stream */
		if (!streaming_enabled)
			disp_clock();
		return events ^ CLOCK_TICK;
	}

	if (events & STOPWATCH_TICK) {
		sw_centiseconds++;
		if (!streaming_enabled)
			disp_stopwatch();
		return events ^ STOPWATCH_TICK;
	}

	/* Leaving BT-PAIRING (upload done or back to the menu) must stop
	 * advertising again unless ble_always_on is set. Deferred to here because
	 * handle_after_rx() can run in the USB ISR. An open link is kept, but a
	 * PIN bypass ends with the menu, or the next client anywhere got it. */
	if (events & BLE_ADV_UPDATE) {
		if (mode != DOWNLOAD)
			ble_security_bypass_end();
		if (!badge_cfg.ble_always_on && mode != DOWNLOAD)
			ble_disable_advertise();
		return events ^ BLE_ADV_UPDATE;
	}

	if (events & SHOW_SLOT_REQ) {
		show_slot_now();
		return events ^ SHOW_SLOT_REQ;
	}

	if (events & PERSIST_SAVE) {
		persist_save_now();
		return events ^ PERSIST_SAVE;
	}

	if (events & AFTER_RX) {
		after_rx();
		return events ^ AFTER_RX;
	}

	if (events & BATT_CHECK) {
		rtc_discipline();	/* keep the clock on the crystal's time */
		static int low;
		int mv = batt_raw2mv(batt_raw());
		if (charging_status() || mv < LOW_BATT_NO_CELL_MV || mv >= LOW_BATT_MV)
			low = 0;
		else if (++low >= LOW_BATT_COUNT)
			low_batt_off();
		return events ^ BATT_CHECK;
	}

	return 0;
}

void ble_setup()
{
	ble_hardwareInit();
	tmos_clockInit();

	peripheral_init();

	devInfo_registerService();
	legacy_registerService();
	batt_registerService();
	ng_registerService();

	/* gap_init() leaves GAPROLE_ADVERT_ENABLED false and nothing outside the
	 * BT-PAIRING menu ever set it, so ble_always_on could only ever disable
	 * something that was already disabled -- you always had to walk into the
	 * menu. Enable it here, after the services are registered, so a client
	 * that connects straight away actually finds them. */
	if (badge_cfg.ble_always_on)
		ble_enable_advertise();
	else
		ble_disable_advertise();
}

static void spawn_tasks()
{
	common_taskid = TMOS_ProcessEventRegister(common_tasks);

	tmos_start_reload_task(common_taskid, ANI_MARQUE, ANI_MARQUE_SPEED_T / 625);
	tmos_start_reload_task(common_taskid, ANI_FLASH, ANI_FLASH_SPEED_T / 625);
	tmos_start_reload_task(common_taskid, SCAN_BOOTLD_BTN,
				SCAN_BOOTLD_BTN_SPEED_T / 625);
	tmos_start_task(common_taskid, ANI_NEXT_STEP, 500000 / 625);
	tmos_start_reload_task(common_taskid, BATT_CHECK, BATT_CHECK_T / 625);
}

static void start_ble_animation()
{
	tmos_stop_task(common_taskid, ANI_NEXT_STEP);
	tmos_stop_task(common_taskid, ANI_MARQUE);
	tmos_stop_task(common_taskid, ANI_FLASH);
	fb_clear();

	tmos_start_reload_task(common_taskid, BLE_NEXT_STEP, 500000 / 625);
}

static void start_normal_animation()
{
	tmos_start_reload_task(common_taskid, ANI_MARQUE, ANI_MARQUE_SPEED_T / 625);
	tmos_start_reload_task(common_taskid, ANI_FLASH, ANI_FLASH_SPEED_T / 625);
	tmos_start_task(common_taskid, ANI_NEXT_STEP, 500000 / 625);
	tmos_stop_task(common_taskid, BLE_NEXT_STEP);
}

static void resume_from_streaming()
{
	/* Upstream keyed this on ble_always_on, assuming a stream could only
	 * start from BT-PAIRING. Over USB, or from the slots, that put the
	 * pairing animation up after every stream. */
	if (mode != DOWNLOAD) {
		start_normal_animation();
	} else {
		start_ble_animation();
	}
}

static void stop_all_animation()
{
	tmos_stop_task(common_taskid, ANI_NEXT_STEP);
	tmos_stop_task(common_taskid, ANI_MARQUE);
	tmos_stop_task(common_taskid, ANI_FLASH);
	tmos_stop_task(common_taskid, BLE_NEXT_STEP);
	fb_clear();
}

void return_to_menu();

uint8_t streaming_setting(uint8_t *params, uint16_t len)
{
	if (params[0] == 0x00) { // enter streaming mode
		stop_all_animation();
		demos_stop();
		streaming_enabled = 1;
		grey_active = 0;
	} else if (params[0] == 0x01) { // return to normal mode
		streaming_enabled = 0;
		grey_active = 0;
		/* Go back to whatever was showing. Upstream always resumed the
		 * bitmap animation, so after streaming from clock mode the slots
		 * ran with the clock still drawing over them every second. */
		if (clock_active)
			disp_clock();
		else if (sw_screen)
			disp_stopwatch();
		else if (mode == MENU)
			return_to_menu();
		else
			resume_from_streaming();
	}
	return 0;
}

uint8_t stream_bitmap(uint8_t *params, uint16_t len)
{
	if (! streaming_enabled) {
		return -1;
	}

	tmos_memcpy(fb, params, min(LED_COLS * 2, len));
	grey_active = 0;
	return 0;
}

/* ng command 0x09: one 16-level frame as 4 bit planes, plane 0 (weight 1)
 * first, each plane 44 little-endian column words, bit 0 = top row. */
uint8_t stream_grey(uint8_t *params, uint16_t len)
{
	if (! streaming_enabled)
		return -1;
	if (len < sizeof(fb_grey))
		return -1;
	/* planes -> levels -> brightness-scaled levels -> planes, a column at a
	 * time straight from the payload (no 352-byte copy on the USB ISR stack) */
	grey_lut_update();
	for (int c = 0; c < LED_COLS; c++) {
		uint16_t in[4], out[4] = { 0, 0, 0, 0 };
		for (int p = 0; p < 4; p++) {
			int i = (p * LED_COLS + c) * 2;
			in[p] = params[i] | (params[i + 1] << 8);
		}
		for (int y = 0; y < LED_ROWS; y++) {
			int l = 0;
			for (int p = 0; p < 4; p++)
				l |= ((in[p] >> y) & 1) << p;
			l = grey_lut[l];
			for (int p = 0; p < 4; p++)
				out[p] |= ((l >> p) & 1) << y;
		}
		for (int p = 0; p < 4; p++)
			fb_grey[p][c] = out[p];
	}
	grey_active = 1;
	return 0;
}

static void debug_init()
{
	GPIOA_SetBits(GPIO_Pin_9);
	GPIOA_ModeCfg(GPIO_Pin_8, GPIO_ModeIN_PU);
	GPIOA_ModeCfg(GPIO_Pin_9, GPIO_ModeOut_PP_5mA);
	UART1_DefInit();
	UART1_BaudRateCfg(921600);
}

static void disp_bat_stt(int bat_percent, int col, int row)
{
	if (bat_percent < 0) {
		xbm2fb(&batwarn_xbm, fb, col, row);
		return;
	}

	xbm2fb(&bat_xbm, fb, col, row);
	bat_percent /= 10;
	for (int i=1; i <= bat_percent; i++) {
		fb[col + i] = fb[col];
	}
}

static void fb_putchar(char c, int col, int row)
{
	for (int i=0; i < 6; i++) {
		if (col + i >= LED_COLS) break;
		fb[col + i] = (fb[col + i] & ~(0x7f << row))
				| (font5x7[c - ' '][i] << row);
	}
}

static void fb_puts(char *s, int len, int col, int row)
{
	while (*s && len--) {
		fb_putchar(*s, col, row);
		col += 6;
		s++;
	}
}

/* menu text: the mini font (the games keep font3x5), spaced by width
 * like badgetool does: blank columns trimmed, one between letters, a space
 * 2 px. Returns the width drawn (without the gap after). */
static int fb_putchar_small(char c, int col, int row)
{
    if (c == ' ')
        return 2;
    if (c < ' ' || c > '~')
        c = '?';
    const uint8_t *g = font_mini[c - ' '];
    int x0 = 0, x1 = 2;
    while (x0 < 2 && !g[x0])
        x0++;
    while (x1 > x0 && !g[x1])
        x1--;
    for (int i = x0; i <= x1; i++, col++) {
        if (col >= LED_COLS) break;
        fb[col] = (fb[col] & ~(0x1f << row)) | (g[i] << row);
    }
    return x1 - x0 + 1;
}

static void fb_puts_small(char *s, int len, int col, int row)
{
    while (*s && len--) {
        col += fb_putchar_small(*s, col, row) + (*s != ' ');
        s++;
    }
}

/* The pairing PIN, so whoever holds the badge can pair a new device */
static void disp_passkey(uint32_t code)
{
	fb_clear();
	char buf[7];
	for (int i = 5; i >= 0; i--) {
		buf[i] = '0' + code % 10;
		code /= 10;
	}
	buf[6] = '\0';
	fb_puts(buf, 6, 4, 2);   // 6 x 6 cols, centered on 44 cols, row 2
}

static void disp_clock()
{
    uint16_t year, month, day, hour, minute, second;
    rtc_get_time(&year, &month, &day, &hour, &minute, &second);
    fb_clear();

    char buf[6];
    buf[0] = '0' + hour / 10;
    buf[1] = '0' + hour % 10;
    buf[2] = ':';
    buf[3] = '0' + minute / 10;
    buf[4] = '0' + minute % 10;
    buf[5] = '\0';
    if (rtc_time_quality() < RTC_Q_ESTIMATE)	/* not to be trusted: see rtc.h */
        buf[0] = buf[1] = buf[3] = buf[4] = '-';

    fb_puts(buf, 5, 2, 2);
}

static void disp_menu()
{
    fb_clear();

    int page = menu_cursor / 2;
    int item0 = page * 2;
    int item1 = page * 2 + 1;

    // top item
    if (menu_cursor == item0)
        fb_putchar_small('>', 0, 0);
    fb_puts_small((char *)menu_labels[item0],
                  strlen(menu_labels[item0]), 4, 0);

    // bottom item
    if (item1 < MENU_ITEMS_COUNT) {
        if (menu_cursor == item1)
            fb_putchar_small('>', 0, 6);
        fb_puts_small((char *)menu_labels[item1],
                      strlen(menu_labels[item1]), 4, 6);
    }
}

static void menu_up(){
	menu_cursor--;
    if (menu_cursor < 0) menu_cursor = MENU_ITEMS_COUNT - 1;
    disp_menu();
}

static void menu_down(){
	menu_cursor++;
	if(menu_cursor > MENU_ITEMS_COUNT - 1) menu_cursor = 0;
	disp_menu();
}

static void enter_bt_pairing()
{
	mode = DOWNLOAD;
	ble_security_bypass_end();
	/* KEY1 short press used to stay on menu_up, which redrew the menu
	 * while BLE_NEXT_STEP kept drawing the BT animation over it. */
	btn_onOnePress(KEY1, return_to_menu);
	btn_onOnePress(KEY2, NULL);
	btn_onLongPress(KEY1, NULL);
	btn_onLongPress(KEY2, return_to_menu);
	ble_enable_advertise();
	if (badge_cfg.ble_security) {
#if HW_KEY_COUNT == 4
		auxbtn_onOnePress(KEY4, bt_pairing_bypass);
#else
		btn_onLongPress(KEY1, bt_pairing_bypass);
#endif
		tmos_stop_task(common_taskid, BLE_NEXT_STEP);
		disp_passkey(badge_cfg.ble_passkey);
	} else {
		start_ble_animation();
#if HW_KEY_COUNT == 4
		auxbtn_onOnePress(KEY4, return_to_menu);
#else
		btn_onLongPress(KEY1, return_to_menu);
#endif
	}
}

/* The PIN or the security switch changed over USB (ble_security_changed()):
 * BT-PAIRING still showed the old state, so set it up again. */
void bt_pairing_refresh()
{
	if (mode == DOWNLOAD && !streaming_enabled)
		enter_bt_pairing();
}

static void menu_select(){
    switch (menu_cursor) {
        case MENU_IDX_ANIMATION:
            remember_mode(MODE_KIND_ANIMATION, 0);
            mode = NORMAL;
            mode_setup_normal();	/* sets the keys too */
            break;
        case MENU_IDX_BLE:
			enter_bt_pairing();
			break;
        case MENU_IDX_CLOCK:
            enter_clock_submenu();
            break;
        case MENU_IDX_GAMES:
            enter_games_submenu();
            break;
        case MENU_IDX_TEXT:
            enter_text_submenu();
            break;
        case MENU_IDX_DEMOS:
            enter_demos_submenu();
            break;
        case MENU_IDX_SECURITY:
            enter_security_submenu();
            break;
        case MENU_IDX_OFF:
            mode = POWER_OFF;
            poweroff();
            break;
    }
}

static void disp_stopwatch()
{
    uint32_t cs = sw_centiseconds;
    uint32_t minutes = cs / 6000;
    uint32_t seconds = (cs % 6000) / 100;
    uint32_t centis  = cs % 100;

    char buf[8];
    buf[0] = '0' + minutes % 10;  // M:SS:cs - to be able to fit it on the badge at the usual font size 5x7
    buf[1] = ':';
    buf[2] = '0' + seconds / 10;
    buf[3] = '0' + seconds % 10;
    buf[4] = ':';
    buf[5] = '0' + centis / 10;
    buf[6] = '0' + centis % 10;
    buf[7] = '\0';

    fb_clear();
    fb_puts(buf, 7, 2, 2);  
}

static void sw_startstop()
{
    if (sw_state == SW_STOPPED) {
        sw_state = SW_RUNNING;
        tmos_start_reload_task(common_taskid, STOPWATCH_TICK, 10000 / 625);
    } else {
        sw_state = SW_STOPPED;
        tmos_stop_task(common_taskid, STOPWATCH_TICK);
    }
}

static void sw_reset()
{
    sw_centiseconds = 0;
    disp_stopwatch();
}

static void sw_back()
{
    sw_screen = 0;
    sw_state = SW_STOPPED;
    tmos_stop_task(common_taskid, STOPWATCH_TICK);
    enter_clock_submenu();
}

// Clock submenu: 0 = Time, 1 = Stopwatch
static int clock_submenu_sel = 0;

static void disp_clock_submenu()
{
    fb_clear();
    if (clock_submenu_sel == 0)
        fb_putchar_small('>', 0, 0);
    else
        fb_putchar_small('>', 0, 6);

    fb_puts_small("Time", 4, 4, 0);
    fb_puts_small("Stopwatch", 9, 4, 6);
}

static void clock_submenu_nav()
{
    clock_submenu_sel ^= 1;
    disp_clock_submenu();
}

static void clock_submenu_select()
{
    if (clock_submenu_sel == 0) {
        // Enter Time mode
        clock_active = 1;
        tmos_start_reload_task(common_taskid, CLOCK_TICK, 1000000 / 625);
        btn_onOnePress(KEY1, NULL);
        btn_onOnePress(KEY2, NULL);
		btn_onLongPress(KEY1, NULL);
        btn_onLongPress(KEY2, enter_clock_submenu);
    } else {
        // Enter Stopwatch mode
        sw_screen = 1;
        sw_state = SW_STOPPED;
        sw_centiseconds = 0;
        disp_stopwatch();
        btn_onOnePress(KEY1, sw_startstop);
        btn_onOnePress(KEY2, sw_reset);
		btn_onLongPress(KEY1, NULL);
        btn_onLongPress(KEY2, sw_back);
    }
}

static int security_submenu_sel = 0;  // 0 = ENABLE, 1 = DISABLE 

static void disp_security_submenu()
{
    fb_clear();
    if (security_submenu_sel == 0)
        fb_putchar_small('>', 0, 0);
    else
        fb_putchar_small('>', 0, 6);

    fb_puts_small("Enable", 6, 4, 0);
    fb_puts_small("Disable", 7, 4, 6);
}

static void security_submenu_nav()
{
    security_submenu_sel ^= 1;
    disp_security_submenu();
}

static void security_submenu_select()
{
    badge_cfg.ble_security = (security_submenu_sel == 0) ? 1 : 0;
    cfg_writeflash_def(&badge_cfg);
    ble_security_changed();
    return_to_menu();
}

static void bt_pairing_bypass()
{
    ble_security_bypass();      // let the next client in without pairing
#if HW_KEY_COUNT == 4
    auxbtn_onOnePress(KEY4, return_to_menu);  // restore KEY4 to normal
#else
    btn_onLongPress(KEY1, return_to_menu);    // restore KEY1 long-press to normal
#endif
    start_ble_animation();      // drop PIN display, show BT animation
}

static void enter_security_submenu()
{
    stop_all_animation();
    // cursor starts on current state
    security_submenu_sel = badge_cfg.ble_security ? 0 : 1;
    btn_onOnePress(KEY1, security_submenu_nav);   // navigate up/down
    btn_onOnePress(KEY2, security_submenu_nav);   // navigate up/down
#if HW_KEY_COUNT == 4
    auxbtn_onOnePress(KEY3, security_submenu_select);  // confirm
    auxbtn_onOnePress(KEY4, return_to_menu);           // cancel
#else
    btn_onLongPress(KEY1, security_submenu_select);    // confirm
    btn_onLongPress(KEY2, return_to_menu);              // cancel
#endif
    disp_security_submenu();
}

static void enter_clock_submenu()
{
    clock_active = 0;
    tmos_stop_task(common_taskid, CLOCK_TICK);
    stop_all_animation();
    clock_submenu_sel = 0;

    btn_onOnePress(KEY1, clock_submenu_nav);
    btn_onOnePress(KEY2, clock_submenu_nav);
#if HW_KEY_COUNT == 4
	btn_onLongPress(KEY1, NULL);
    btn_onLongPress(KEY2, NULL);
    auxbtn_onOnePress(KEY3, clock_submenu_select);
    auxbtn_onOnePress(KEY4, return_to_menu);
#else
    btn_onLongPress(KEY1, clock_submenu_select);
    btn_onLongPress(KEY2, return_to_menu);
#endif

    disp_clock_submenu();
}

// Games submenu: 0 = Snake, 1 = Flappy, 2 = Pong
#define GAMES_COUNT 3
static int games_submenu_sel = 0;

static void disp_games_submenu(void)
{
    fb_clear();
    static const char *labels[] = { "Snake", "Flappy", "Pong" };

    int page  = games_submenu_sel / 2;
    int item0 = page * 2;
    int item1 = page * 2 + 1;

    if (games_submenu_sel == item0)
        fb_putchar_small('>', 0, 0);
    fb_puts_small((char *)labels[item0], strlen(labels[item0]), 4, 0);

    if (item1 < GAMES_COUNT) {
        if (games_submenu_sel == item1)
            fb_putchar_small('>', 0, 6);
        fb_puts_small((char *)labels[item1], strlen(labels[item1]), 4, 6);
    }
}

static void games_submenu_up(void)
{
    games_submenu_sel = (games_submenu_sel + GAMES_COUNT - 1) % GAMES_COUNT;
    disp_games_submenu();
}

static void games_submenu_nav(void)
{
    games_submenu_sel = (games_submenu_sel + 1) % GAMES_COUNT;
    disp_games_submenu();
}

static void games_submenu_select(void)
{
    mode = GAME;
    stop_all_animation();
    switch (games_submenu_sel) {
        case 0:
            game_start((uint16_t *)fb);
            break;
        case 1:
            flappy_start((uint16_t *)fb);
            break;
        case 2:
            pong_start((uint16_t *)fb);
            break;
    }
}

static void enter_games_submenu(void)
{
    games_submenu_sel = 0;
    stop_all_animation();

    /* like the main menu: KEY1 (top) up, KEY2 (by the USB port) down */
    btn_onOnePress(KEY1, games_submenu_up);
    btn_onOnePress(KEY2, games_submenu_nav);
#if HW_KEY_COUNT == 4
    auxbtn_onOnePress(KEY3, games_submenu_select);
    auxbtn_onOnePress(KEY4, return_to_menu);
#else
    btn_onLongPress(KEY1, games_submenu_select);
    btn_onLongPress(KEY2, return_to_menu);
#endif

    disp_games_submenu();
}

/* Demos submenu: grey-level visuals, each runs until a button is pressed */
static const struct {
    const char *label;
    int demo;			/* enum demo_id */
} demos_menu[] = {
    { "Mandel",    DEMO_MANDEL },
    { "Fire",      DEMO_FIRE },
    { "Starfield", DEMO_STARS },
    { "Lissajous", DEMO_LISSA },
    { "Life",      DEMO_LIFE },
    { "Matrix",    DEMO_MATRIX },
    { "Lava Lamp", DEMO_LAVA },
};
#define DEMOS_FIXED_COUNT (sizeof(demos_menu) / sizeof(demos_menu[0]))
/* then one entry per video clip, see demos.h */
#define DEMOS_MENU_COUNT (DEMOS_FIXED_COUNT + clips_count())	/* the uploaded one comes and goes */
static int demos_submenu_sel = 0;

static const char *demos_label(int i)
{
    if (i >= (int)DEMOS_FIXED_COUNT)
        return clip_name(i - DEMOS_FIXED_COUNT);
    return demos_menu[i].label;
}

static void disp_demos_submenu(void)
{
    fb_clear();
    if (demos_submenu_sel >= (int)DEMOS_MENU_COUNT)	/* the uploaded clip went */
        demos_submenu_sel = 0;
    int item0 = (demos_submenu_sel / 2) * 2;
    int item1 = item0 + 1;

    if (demos_submenu_sel == item0)
        fb_putchar_small('>', 0, 0);
    fb_puts_small((char *)demos_label(item0),
                  strlen(demos_label(item0)), 4, 0);
    if (item1 < (int)DEMOS_MENU_COUNT) {
        if (demos_submenu_sel == item1)
            fb_putchar_small('>', 0, 6);
        fb_puts_small((char *)demos_label(item1),
                      strlen(demos_label(item1)), 4, 6);
    }
}

static void demos_submenu_up(void)
{
    demos_submenu_sel = (demos_submenu_sel + DEMOS_MENU_COUNT - 1) % DEMOS_MENU_COUNT;
    disp_demos_submenu();
}

static void demos_submenu_nav(void)
{
    demos_submenu_sel = (demos_submenu_sel + 1) % DEMOS_MENU_COUNT;
    disp_demos_submenu();
}

static void demos_submenu_select(void)
{
    mode = GAME;
    stop_all_animation();
    if (demos_submenu_sel >= (int)DEMOS_FIXED_COUNT)
        demos_start_clip(demos_submenu_sel - DEMOS_FIXED_COUNT);
    else
        demos_start(demos_menu[demos_submenu_sel].demo);
}

static void enter_demos_submenu(void)
{
    demos_submenu_sel = 0;
    stop_all_animation();

    /* like the main menu: KEY1 (top) up, KEY2 (by the USB port) down */
    btn_onOnePress(KEY1, demos_submenu_up);
    btn_onOnePress(KEY2, demos_submenu_nav);
#if HW_KEY_COUNT == 4
    auxbtn_onOnePress(KEY3, demos_submenu_select);
    auxbtn_onOnePress(KEY4, return_to_menu);
#else
    btn_onLongPress(KEY1, demos_submenu_select);
    btn_onLongPress(KEY2, return_to_menu);
#endif

    disp_demos_submenu();
}

/* Text submenu: the stored messages in different grey-level styles. The
 * last style used stays selected until the badge restarts. */
static const struct {
    const char *label;
    int demo;
} text_menu[] = {
    { "Glide",   DEMO_TXT_GLIDE },
    { "Wave",    DEMO_TXT_WAVE },
    { "Shine",   DEMO_TXT_SHINE },
    { "Glitch",  DEMO_TXT_GLITCH },
    { "Burn",    DEMO_TXT_BURN },
    { "Decode",  DEMO_TXT_DECODE },
    { "Type",    DEMO_TXT_TYPE },
    { "Pulse",   DEMO_TXT_PULSE },
    { "Fade",    DEMO_TXT_FADE },
};
#define TEXT_MENU_COUNT ((int)(sizeof(text_menu) / sizeof(text_menu[0])))
static int text_submenu_sel = 0;

static void disp_text_submenu(void)
{
    fb_clear();
    int item0 = (text_submenu_sel / 2) * 2;
    int item1 = item0 + 1;

    if (text_submenu_sel == item0)
        fb_putchar_small('>', 0, 0);
    fb_puts_small((char *)text_menu[item0].label,
                  strlen(text_menu[item0].label), 4, 0);
    if (item1 < TEXT_MENU_COUNT) {
        if (text_submenu_sel == item1)
            fb_putchar_small('>', 0, 6);
        fb_puts_small((char *)text_menu[item1].label,
                      strlen(text_menu[item1].label), 4, 6);
    }
}

static void text_submenu_up(void)
{
    text_submenu_sel = (text_submenu_sel + TEXT_MENU_COUNT - 1) % TEXT_MENU_COUNT;
    disp_text_submenu();
}

static void text_submenu_down(void)
{
    text_submenu_sel = (text_submenu_sel + 1) % TEXT_MENU_COUNT;
    disp_text_submenu();
}

static void text_submenu_select(void)
{
    mode = GAME;
    stop_all_animation();
    demos_start(text_menu[text_submenu_sel].demo);
}

static void enter_text_submenu(void)
{
    stop_all_animation();

    /* like the main menu: KEY1 (top) up, KEY2 (by the USB port) down */
    btn_onOnePress(KEY1, text_submenu_up);
    btn_onOnePress(KEY2, text_submenu_down);
#if HW_KEY_COUNT == 4
    auxbtn_onOnePress(KEY3, text_submenu_select);
    auxbtn_onOnePress(KEY4, return_to_menu);
#else
    btn_onLongPress(KEY1, text_submenu_select);
    btn_onLongPress(KEY2, return_to_menu);
#endif

    disp_text_submenu();
}

void return_to_menu()
{
    demos_stop();
    stop_all_animation();
    tmos_stop_task(common_taskid, CLOCK_TICK);
    tmos_stop_task(common_taskid, STOPWATCH_TICK);
    sw_state = SW_STOPPED;
    sw_screen = 0;
    clock_active = 0;

    mode = MENU;
    tmos_set_event(common_taskid, BLE_ADV_UPDATE);
    btn_onOnePress(KEY1, menu_up);
    btn_onOnePress(KEY2, menu_down);
#if HW_KEY_COUNT == 4
    btn_onLongPress(KEY1, NULL);
    btn_onLongPress(KEY2, NULL);
    auxbtn_onOnePress(KEY3, menu_select);
    auxbtn_onOnePress(KEY4, return_to_menu);
#else
    btn_onLongPress(KEY1, menu_select);
    btn_onLongPress(KEY2, NULL);
#endif
    disp_menu();
}

/* Sleep up to ms, polling the keys. Returns 1 (after the key is released)
 * if one was pressed, so the charging screen can be left. */
static int wait_or_key(int ms)
{
	for (; ms > 0; ms -= 10) {
		if (isPressed(KEY1) || isPressed(KEY2)) {
			while (isPressed(KEY1) || isPressed(KEY2))
				DelayMs(10);
			return 1;
		}
		DelayMs(10);
	}
	return 0;
}

/* Battery voltage on top, raw ADC below, right of the battery icon:
 * two lines of the 3x5 font fill the 11 rows exactly. */
static void disp_batt_numbers(int raw)
{
	int mv = batt_raw2mv(raw);
	char v[6] = { '0' + (mv / 1000) % 10, '.', '0' + (mv / 100) % 10,
	              '0' + (mv / 10) % 10, 'V', 0 };
	char r[5] = { '0' + (raw / 1000) % 10, '0' + (raw / 100) % 10,
	              '0' + (raw / 10) % 10, '0' + raw % 10, 0 };
	for (int c = 17; c < LED_COLS; c++)
		fb[c] = 0;
	fb_puts_small(v, 5, 18, 0);
	fb_puts_small(r, 4, 18, 6);
}

/* The boot charging screen holds up everything after it, BLE included, so
 * it gives up on its own after badge_cfg.charging_screen_s (a key press still
 * skips it). 0 skips it altogether, 255 waits for a key press like upstream
 * did (BLE stays off until then). */
#define CHARGING_SCREEN_UNTIL_KEY 255
static void disp_charging()
{
	int blink = 0;
	int ms = badge_cfg.charging_screen_s * 1000;
	int forever = badge_cfg.charging_screen_s == CHARGING_SCREEN_UNTIL_KEY;
	if (ms == 0)
		return;
	for (int shown = 0; forever || shown < ms; shown += 500) {
		int raw = batt_raw();
		int percent = batt_raw2percent(raw);

		if (charging_status()) {
			disp_bat_stt(blink ? percent : 0, 2, 2);
			/* replaces the FOSSASIA animation + version string */
			disp_batt_numbers(raw);
			fb_lock = 0;	/* not in the main loop yet */
			blink = !blink;
			/* Upstream only left this screen when charging stopped, so on
			 * USB power the badge was stuck here until replugged (and BLE
			 * never came up). Now: key press or charging_screen_s. */
			if (wait_or_key(500))
				return;
		} else {
			disp_bat_stt(percent, 7, 2);
			fb_lock = 0;
			DelayMs(500);
			return;
		}
	}
}

static void low_batt_off()
{
	streaming_enabled = 0;
	demos_stop();
	stop_all_animation();
	fb_clear();
	disp_bat_stt(-1, 15, 2);	/* 13x7 icon, centred */
	fb_lock = 0;
	DelayMs(2000);
	mode = POWER_OFF;
	poweroff();
}

/* KEY1 + KEY2 held for 1 s, from any screen, and holding KEY2 in the demos
 * and text styles: the same as menu -> OFF. poweroff() waits for KEY1 to be
 * released before arming the wake-up. */
void combo_off()
{
	streaming_enabled = 0;
	demos_stop();
	stop_all_animation();
	fb_clear();
	mode = POWER_OFF;
	poweroff();
}

void clean_bmlist()
{
	bm_t *curr_bm = bmlist_current();
	while (curr_bm->next != curr_bm)
		bmlist_drop(curr_bm->next);
}

/* The USB ISR allocates and frees the receive buffer of a legacy upload, and
 * reloading the slots allocates and frees all slot buffers in the main loop.
 * Both on one heap at the same time corrupt it (rapid uploads crashed the
 * badge), so USB interrupts wait while the slots are rebuilt: a few ms, the
 * host just retries. Restores the previous state, USB may not be up yet. */
static uint32_t usb_irq_hold(void)
{
	uint32_t was_on = PFIC_GetStatusIRQ(USB_IRQn);
	PFIC_DisableIRQ(USB_IRQn);
	return was_on;
}

static void usb_irq_release(uint32_t was_on)
{
	if (was_on)
		PFIC_EnableIRQ(USB_IRQn);
}

void reload_bmlist()
{
	uint32_t usb = usb_irq_hold();
	clean_bmlist();
	load_bmlist();
	usb_irq_release(usb);
}

/* Kept in its own EEPROM page (not in badge_cfg: a new field there would
 * change its layout, and every badge's saved settings would fail their check
 * and fall back to defaults). 0x7C00-0x7DFF is the config, the 0x7F00 page
 * the game highscore.
 *  - the last display mode chosen (ANIMATION, a text style, a demo or a
 *    clip), so the badge boots back into it
 *  - the overlay drawn over the demos and clips (badgetool 'overlay'), in
 *    the format demos.c reads, see overlay_blob_check(), and whether KEY2
 *    last showed or hid it
 *  - what the clock needs across power-off (rtc.c) */
#define PERSIST_OFFS     (0x7E00)
#define LAST_MODE_MAGIC  (0x4C)	/* 'L' */
#define OVERLAY_MAGIC    (0x52)	/* 'R': v4, each item with its x, y and outline */
#define OVERLAY_SHOWN    (0x53)	/* 'S' in ov_shown: KEY2 last showed it */

struct persist {
	uint8_t lm_magic, lm_kind, lm_id, lm_check;
	uint8_t ov_magic, ov_len, ov_check, ov_shown;
	uint8_t ov_blob[OVERLAY_BLOB_MAX];
	struct rtc_persist clock;
};
static union {		/* EEPROM_READ/WRITE want it 4-byte aligned */
	uint32_t w[(sizeof(struct persist) + 3) / 4];
	struct persist p;
} persist;
_Static_assert(sizeof(persist) <= EEPROM_PAGE_SIZE, "persist page");
static uint8_t last_kind = 0xFF, last_id = 0xFF;

/* demos.c draws from these */
uint8_t *const overlay_blob = persist.p.ov_blob;
volatile uint8_t overlay_blob_len;
volatile uint8_t overlay_shown;

static uint8_t last_mode_check(uint8_t kind, uint8_t id)
{
	return (uint8_t)(LAST_MODE_MAGIC ^ (kind * 31) ^ (id * 7) ^ 0x5A);
}

static uint8_t blob_check(const uint8_t *b, int len)
{
	uint8_t c = 0x3C ^ len;
	for (int i = 0; i < len; i++)
		c = (uint8_t)((c << 1 | c >> 7) ^ b[i]);
	return c;
}

/* task context only: a page erase and a ~250-byte write */
static void persist_write()
{
	leds_pause();
	if (!EEPROM_ERASE(PERSIST_OFFS, EEPROM_PAGE_SIZE))
		EEPROM_WRITE(PERSIST_OFFS, persist.w, sizeof(persist.w));
	leds_resume();
}

/* Called when a mode starts; writes only when it differs from the saved one */
void remember_mode(int kind, int id)
{
	if (kind == last_kind && id == last_id)
		return;
	last_kind = kind;
	last_id = id;
	persist.p.lm_magic = LAST_MODE_MAGIC;
	persist.p.lm_kind = kind;
	persist.p.lm_id = id;
	persist.p.lm_check = last_mode_check(kind, id);
	persist_write();
}

/* ng misc 12 (USB ISR): the overlay blob, see overlay_blob_check(); empty
 * removes it. Shown at once, saved from the task. */
uint8_t overlay_set(const uint8_t *val, uint16_t len)
{
	if (len > OVERLAY_BLOB_MAX || (len && !overlay_blob_check(val, len)))
		return -1;
	overlay_blob_len = 0;		/* hide while it changes */
	for (int i = 0; i < len; i++)
		overlay_blob[i] = val[i];
	overlay_blob_len = len;
	if (len)
		overlay_shown = 1;	/* just sent: show it */
	overlay_changed();
	tmos_set_event(common_taskid, PERSIST_SAVE);
	return 0;
}

/* KEY2 showed or hid it (task context) */
void overlay_shown_save(void)
{
	persist_save_now();
}

/* ng misc 16: read the overlay back, off u8, n u8 (up to 56). Replies
 * 'O' 'V' 'L' 0 status (0, or 1 = none), len, then the n bytes of the blob
 * from off. Whether it shows is the badge's own (KEY2). */
uint8_t overlay_read_cmd(uint8_t *val, uint16_t len)
{
	uint8_t r[64] = { 'O', 'V', 'L', 0, 1 };
	int n = overlay_blob_len;
	if (n) {
		int off = len > 0 ? val[0] : 0, k = len > 1 ? val[1] : 56;
		if (k > 56)
			k = 56;
		if (off > n)
			off = n;
		if (off + k > n)
			k = n - off;
		r[4] = 0;
		r[5] = n;
		for (int i = 0; i < k; i++)
			r[8 + i] = overlay_blob[off + i];
	}
	ng_send_reply(r, sizeof(r));
	return 0;
}

/* write the whole page as it is now (task context) */
void persist_save_now()
{
	int len = overlay_blob_len;
	persist.p.ov_magic = OVERLAY_MAGIC;
	persist.p.ov_len = len;
	persist.p.ov_check = blob_check(overlay_blob, len);
	persist.p.ov_shown = overlay_shown ? OVERLAY_SHOWN : 0;
	persist_write();
}

/* the same, from the task soon (any context) */
void persist_save_later()
{
	tmos_set_event(common_taskid, PERSIST_SAVE);
}

/* read the page and let the clock correct for the time off; before the
 * demos or anything showing the time start */
static void persist_load()
{
	EEPROM_READ(PERSIST_OFFS, persist.w, sizeof(persist.w));
	rtc_boot(&persist.p.clock);
}

/* Load both, then boot into the remembered mode; ANIMATION if there is
 * none (or it no longer exists, e.g. after flashing fewer clips) */
static void boot_last_mode()
{
	struct persist *p = &persist.p;	/* loaded by persist_load() */
	if (p->ov_magic == OVERLAY_MAGIC && p->ov_len <= OVERLAY_BLOB_MAX
	    && p->ov_check == blob_check(p->ov_blob, p->ov_len)
	    && overlay_blob_check(p->ov_blob, p->ov_len)) {
		overlay_blob_len = p->ov_len;
		overlay_shown = p->ov_shown == OVERLAY_SHOWN;
	} else {	/* none, or an older format: start empty */
		p->ov_magic = 0xFF;
		p->ov_len = 0;
		overlay_blob_len = 0;
	}
	if (p->lm_magic == LAST_MODE_MAGIC
	    && p->lm_check == last_mode_check(p->lm_kind, p->lm_id)) {
		last_kind = p->lm_kind;
		last_id = p->lm_id;
		if (last_kind == MODE_KIND_DEMO && last_id < DEMO_COUNT
		    && last_id != DEMO_VIDEO) {
			mode = GAME;
			demos_start(last_id);
			return;
		}
		if (last_kind == MODE_KIND_CLIP && last_id < clips_count()) {
			mode = GAME;
			demos_start_clip(last_id);
			return;
		}
	}
	mode_setup_normal();
}

/* Long-press KEY1 in normal mode, and in the demos and text styles, cycles
 * the 4 brightness levels. Runs in TMOS task context, so writing the config
 * to EEPROM is safe. */
void cycle_brightness()
{
	badge_cfg.led_brightness =
		(badge_cfg.led_brightness + 1) & (BRIGHTNESS_LEVELS - 1);
	cfg_writeflash_def(&badge_cfg);	/* blanks the LEDs itself, see leds_pause() */
}

static void mode_setup_normal()
{
	/* Also reached from handle_after_rx(), which used to leave `mode` at
	 * MENU so the badge kept drawing the menu after an upload. */
	mode = NORMAL;
	/* The same keys as the demos and text styles: KEY1 (top) short exits
	 * to the menu, held cycles the brightness; KEY2 (by the USB port)
	 * short goes to the next message, held switches the badge off. */
	btn_onOnePress(KEY1, return_to_menu);
	btn_onOnePress(KEY2, bm_transition);
	btn_onLongPress(KEY1, cycle_brightness);
	btn_onLongPress(KEY2, combo_off);
	reload_bmlist();
	bmlist_gohead();          /* show bank 1 after an upload */
	start_normal_animation();
}

static volatile uint8_t show_slot_req;

uint8_t slots_filled(void)
{
	return slots_loaded;
}

/* ng misc fn 9. Can run in the USB ISR, so it only checks and leaves the
 * actual switch to common_tasks. */
uint8_t show_slot_request(uint8_t slot)
{
	if (slot > 7 || !(slots_loaded & (1 << slot)))
		return -1;
	if (mode == GAME || mode == POWER_OFF || streaming_enabled)
		return -4;
	show_slot_req = slot;
	tmos_set_event(common_taskid, SHOW_SLOT_REQ);
	return 0;
}

/* The list only holds the slots that have something in them, so slot N is
 * the Nth set bit of slots_loaded. Leaving clock, stopwatch and menu works
 * like return_to_menu() does; leaving BT-PAIRING like an upload does. */
static void show_slot_now()
{
	if (mode == GAME || mode == POWER_OFF || streaming_enabled)
		return;

	stop_all_animation();
	tmos_stop_task(common_taskid, CLOCK_TICK);
	tmos_stop_task(common_taskid, STOPWATCH_TICK);
	sw_state = SW_STOPPED;
	sw_screen = 0;
	clock_active = 0;
	mode_setup_normal();
	tmos_set_event(common_taskid, BLE_ADV_UPDATE);

	uint8_t slot = show_slot_req;
	if (slots_loaded & (1 << slot)) {	/* else gone since the request: stay on the first one */
		for (uint8_t i = 0; i < slot; i++)
			if (slots_loaded & (1 << i))
				bmlist_gonext();
	}
	/* start_normal_animation() puts the first frame 500 ms out, which left
	 * the screen dark that long after every jump: draw it right away */
	tmos_stop_task(common_taskid, ANI_NEXT_STEP);
	tmos_set_event(common_taskid, ANI_NEXT_STEP);
}

static void disp_ble_off()
{
    fb_clear();
    fb_puts_small("Bluetooth", 9, 4, 0);
    fb_puts_small("Off", 3, 4, 6);
}

/* An upload finished. Over USB this is called from the USB ISR, and the work
 * below reloads the slots (free + malloc) while the main loop may be drawing
 * the current slot from its buffer: use-after-free and heap corruption, a
 * crash once the leak in bmlist_drop() was fixed and buffers really got
 * freed. So only flag it here; common_tasks does the work. */
void handle_after_rx()
{
	tmos_set_event(common_taskid, AFTER_RX);
}

static void after_rx()
{
    if (badge_cfg.reset_rx) {
        SYS_ResetExecute();
    } else {
        tmos_stop_task(common_taskid, CLOCK_TICK);
        tmos_stop_task(common_taskid, STOPWATCH_TICK);
        sw_state = SW_STOPPED;
        clock_active = 0;
        /* Always go back to the normal display. Upstream showed a
         * "BLUETOOTH OFF" screen and then called return_to_menu(), which
         * left the badge sitting in the menu after every upload, and also
         * tore down the BLE link we want kept alive for streaming. */
        mode_setup_normal();
        tmos_set_event(common_taskid, BLE_ADV_UPDATE);
    }
}

int main()
{
	SetSysClock(CLK_SOURCE_PLL_60MHz);
	
	debug_init();
	PRINT("\nDebug console is on UART%d\n", DEBUG);

	/* ng_usb_rx()/ng_cdc_rx() hand anything that is not an ng frame to legacy_usb_rx(). */
	cdc_onWrite(ng_cdc_rx);
	hiddev_onWrite(ng_usb_rx);
	usb_start();

	led_init();
	/* 4-phase brightness needs 88 ticks/frame vs the old 44, so double the
	 * tick rate to keep the panel at ~91 Hz and avoid visible scanning. */
	TMR0_TimerInit(LED_TICK);
	TMR0_ITCfg(ENABLE, TMR0_3_IT_CYC_END);
	PFIC_EnableIRQ(TMR0_IRQn);

	bmlist_init(LED_COLS * 4);

	btn_init();
	btn_onOnePress(KEY1, menu_up);
	btn_onOnePress(KEY2, menu_down);
	btn_onLongPress(KEY1, menu_select);

#if HW_KEY_COUNT == 4
	auxbtn_init();
	auxbtn_onOnePress(KEY3, menu_select);
	auxbtn_onOnePress(KEY4, return_to_menu);
#endif

	power_init();
	/* Load the config before the charging screen: USB commands are live
	 * from usb_start() on, and a save_cfg while still on the charging
	 * screen used to write the zeroed, not-yet-loaded config to EEPROM. */
	cfg_init();
	in_charging_screen = 1;
	disp_charging();
	in_charging_screen = 0;
	xbm_t spl = {
		.bits = &(badge_cfg.splash_bm_bits),
		.w = badge_cfg.splash_bm_w,
		.h = badge_cfg.splash_bm_h,
		.fh = badge_cfg.splash_bm_fh,
	};
	/* speedT == 0 disables the intro entirely, so an upload shows up at once. */
	if (badge_cfg.splash_speedT)
		play_splash(&spl, 0, 0, badge_cfg.splash_speedT);

	uint32_t usb = usb_irq_hold();
	load_bmlist();
	usb_irq_release(usb);

	ble_setup();
	/* bit7 = pre-emption priority. Let the LED tick interrupt the radio and
	 * USB handlers; when it had to wait for them, a column stayed lit for a
	 * whole BLE/USB interrupt instead of one tick and blipped brightly. The
	 * tick itself only takes a few us. */
	PFIC_SetPriority(TMR0_IRQn, 0x00);
	PFIC_SetPriority(BLEB_IRQn, 0x80);
	PFIC_SetPriority(BLEL_IRQn, 0x80);
	PFIC_SetPriority(USB_IRQn, 0x80);

	spawn_tasks();
	btn_init_task();
	btn_onCombo(combo_off);
#if HW_KEY_COUNT == 4
	auxbtn_init_task();
#endif
	game_init();
	flappy_init();
	pong_init();
	demos_init();
	stop_all_animation();

	/* Boot straight into the last display mode (the text slots at first)
	 * instead of the menu. */
	persist_load();
	boot_last_mode();
	while (1) {
		TMOS_SystemProcess();
		fb_lock = 0;
	}
}

__INTERRUPT
__HIGH_CODE
void TMR0_IRQHandler(void)
{
	static int i;
	static uint16_t lfsr = 0xACE1;
	int state;

	if (TMR0_GetITFlag(TMR0_3_IT_CYC_END)) {
		if (leds_paused) {
			TMR0_ClearITFlag(TMR0_3_IT_CYC_END);
			return;
		}
		i++;
		if ((i >> 1) >= LED_COLS)	/* 22 double columns x 4 ticks */
			i = 0;
		state = i&3;

		if (grey_active) {
			int dcol = i >> 2;
			int next;
			uint32_t period;

			led_write2dcol(dcol, fb_grey_show[state][dcol * 2],
					fb_grey_show[state][dcol * 2 + 1]);

			/* Take the next frame during the longest tick of the last
			 * column, so the copy never eats into a short tick. */
			if (state == 3 && dcol == LED_COLS / 2 - 1)
				for (int p = 0; p < 4; p++)
					for (int c = 0; c < LED_COLS; c++)
						fb_grey_show[p][c] = fb_grey[p][c];

#if GREY_CNT_END_IMMEDIATE
			next = state;
#else
			next = (state + 1) & 3;
#endif
			period = GREY_UNIT << next;
			if (next == 3) {
				/* keep the radio-friendly jitter, on the long tick only */
				lfsr ^= lfsr << 7;
				lfsr ^= lfsr >> 9;
				lfsr ^= lfsr << 8;
				period += lfsr % (2 * LED_TICK_DITHER + 1);
				period -= LED_TICK_DITHER;
			}
			R32_TMR0_CNT_END = period;
			TMR0_ClearITFlag(TMR0_3_IT_CYC_END);
			return;
		}

		if (state == 0) {
			if (i == 0) {
				if (!fb_lock)
					for (int c = 0; c < LED_COLS; c++)
						fb_show[c] = fb[c];
			}
			led_write2dcol(i >> 2, fb_show[i >> 1], fb_show[(i >> 1) + 1]);
		}
		else if (state > (badge_cfg.led_brightness&3))
			leds_releaseall();

		/* xorshift16; the new period applies from the next tick */
		lfsr ^= lfsr << 7;
		lfsr ^= lfsr >> 9;
		lfsr ^= lfsr << 8;
		R32_TMR0_CNT_END = LED_TICK - LED_TICK_DITHER
				+ lfsr % (2 * LED_TICK_DITHER + 1);

		TMR0_ClearITFlag(TMR0_3_IT_CYC_END);
	}
}
