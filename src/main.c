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
#include "pet.h"
#include "plug.h"
#include "mandel.h"
#include "fire.h"
#include "demos.h"
#include "userclip.h"
#include "usbsend.h"
#include "playlist.h"
#include "startup.h"

#include "power.h"
#include "data.h"
#include "config.h"
#include "rtc.h"
#include "fontmini.h"
#include "font4x6.h"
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
    CLOCK_UNUSED,	/* was CLOCK MODE; the apps know the numbers after it */
	GAME,
	POWER_OFF,
    MODES_COUNT,
};

static uint8_t last_kind = 0xFF, last_id = 0xFF;
static int menu_cursor=0;
static int games_submenu_sel, demos_submenu_sel, clips_submenu_sel, connect_submenu_sel;
static const char *menu_labels[] = {
	"Classic",
	"FancyTxt",	/* what fits beside the picture */
	"Clips",
	"Clocks",
	"Demos",
	"Games",
	"Playlist",
	"Connect",
	"Off"
};
enum {
	MENU_IDX_ANIMATION,
	MENU_IDX_TEXT,
	MENU_IDX_CLIPS,
	MENU_IDX_CLOCKS,
	MENU_IDX_DEMOS,
	MENU_IDX_GAMES,
	MENU_IDX_PLAYLIST,
	MENU_IDX_CONNECT,
	MENU_IDX_OFF,
	MENU_ITEMS_COUNT
};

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
#define PLAYLIST_TICK		(1 << 5)
#define PLAYLIST_REQ		(1 << 6)
#define BLE_ADV_UPDATE 		(1 << 7)
#define SHOW_SLOT_REQ		(1 << 8)
#define AFTER_RX		(1 << 9)
#define BATT_CHECK		(1 << 10)
#define PERSIST_SAVE		(1 << 11)
#define STREAM_SYNC		(1 << 12)
#define STREAM_TICK		(1 << 13)
#define USB_SEND		(1 << 14)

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

static tmosTaskID common_taskid = INVALID_TASK_ID ;

volatile uint16_t fb[LED_COLS] __attribute__((aligned(4))) = {0};
/* The LED ISR shows fb_show, a copy of fb taken at the start of each frame.
 * Redraws clear fb and then draw into it; if the ISR caught a column pair in
 * between, the 1-2 pixels drawn so far got the whole column's current and
 * flashed bright. fb_clear() sets fb_lock, the main loop drops it after each
 * TMOS pass, and the ISR only takes a new copy while it is unlocked. */
static volatile uint16_t fb_show[LED_COLS];
volatile int fb_lock;

/* The 16-level picture, as 4 bit planes: fb_grey[p][col] holds bit p of the
 * level of every pixel in that column (bit 0 = top row). How it is lit:
 * grey_step() in leddrv.c. */
volatile uint16_t fb_grey[4][LED_COLS] __attribute__((aligned(4)));

volatile int grey_active;

static inline void fb_clear(void)
{
	fb_lock = 1;
	memset((void *)fb, 0, sizeof(fb));
}
/* 0 = hold the current bank; KEY2 (bm_transition) steps/toggles. */
volatile int mode, is_play_sequentially = 0;
/* The menu is lit like the greys, at this level: about a sixth of the light its
 * thin letters get from the code below, which hurt the eyes. */
#define MENU_LEVEL	11
static volatile uint8_t menu_ready;	/* mode is MENU while it boots, too */
volatile int in_charging_screen;	/* boot not finished yet, BLE not started */
volatile int streaming_enabled;
/* see stream_sync() */
static uint8_t stream_on, stream_demo;	/* demo: a demo, text style, clip or clock was on */
static volatile uint8_t stream_seen, stream_quiet;	/* a frame came; ticks since the last */
static volatile uint8_t stream_limit;	/* that many end the stream; 0 = never */
static volatile uint8_t stream_grey_on;
#define STREAM_TICK_T	(500000 / 625)	/* 0.5 s */

__HIGH_CODE

static void mode_setup_normal();
static void boot_last_mode();
static void persist_load();
static void low_batt_off();
static void show_slot_now();
static void playlist_tick(void);
static void playlist_requests(void);
static void after_rx();
static void disp_menu();
static void roll_draw(void);
static volatile uint8_t roll_on;	/* the menu's picture is in fb_grey, see roll_draw() */
void return_to_menu();
static void stream_sync();
static void enter_games_submenu(void);
static void enter_demos_submenu(void);
static void enter_clips_submenu(int kind);
#define LIST_SEND 2	/* not a kind: all clips, then your own clocks, to send */
static void enter_text_submenu(void);
static void enter_security_submenu();
static void enter_connect_submenu(void);
static void return_to_connect(void);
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
	if (!loaded) {	/* only empty messages: keep the one in the list, blank;
			 * dropping it left no list at all and a crash */
		memset(curr_bm->buf, 0, curr_bm->width * sizeof(*curr_bm->buf));
		curr_bm->modes = 0;
		curr_bm->is_flash = curr_bm->is_marquee = 0;
		return;
	}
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

	if ((events & ANI_NEXT_STEP) && roll_on && mode == MENU) {
		roll_draw();
		return events ^ ANI_NEXT_STEP;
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

	if (events & USB_SEND) {
		int wait = usbsend_poll();
		if (wait > 0)
			tmos_start_task(common_taskid, USB_SEND, wait);
		else if (!wait)
			tmos_set_event(common_taskid, USB_SEND);
		return events ^ USB_SEND;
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

	if (events & PLAYLIST_TICK) {
		playlist_tick();
		return events ^ PLAYLIST_TICK;
	}

	if (events & PLAYLIST_REQ) {
		playlist_requests();
		return events ^ PLAYLIST_REQ;
	}

	if (events & SHOW_SLOT_REQ) {
		show_slot_now();
		return events ^ SHOW_SLOT_REQ;
	}

	if (events & PERSIST_SAVE) {
		persist_save_now();
		return events ^ PERSIST_SAVE;
	}

	if (events & STREAM_SYNC) {
		stream_sync();
		return events ^ STREAM_SYNC;
	}

	if (events & STREAM_TICK) {
		/* the page was closed or crashed: don't sit on its last picture.
		 * Only if it asked for that: some send a picture once and leave it */
		if (stream_seen && streaming_enabled && stream_limit
		    && ++stream_quiet >= stream_limit) {
			streaming_enabled = 0;
			stream_sync();
		}
		return events ^ STREAM_TICK;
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

static void stop_all_animation()
{
	tmos_stop_task(common_taskid, ANI_NEXT_STEP);
	tmos_stop_task(common_taskid, ANI_MARQUE);
	tmos_stop_task(common_taskid, ANI_FLASH);
	tmos_stop_task(common_taskid, BLE_NEXT_STEP);
	fb_clear();
}

void return_to_menu();

/* Streaming. streaming_enabled says what the app or the buttons want (set in
 * the USB ISR or a task); stream_sync() makes it so, in the task: stopped from
 * the ISR, a demo that was just drawing a frame would carry on over the stream. */
void bt_pairing_refresh();

static void stream_sync()
{
	if (stream_on == !!streaming_enabled)
		return;
	stream_on = !!streaming_enabled;
	if (stream_on) {
		stream_demo = demos_shows != 0;
		if (mode != GAME || stream_demo)	/* a game plays on, unseen */
			stop_all_animation();
		if (stream_demo)
			demos_stop();
		grey_active = stream_grey_on;
		tmos_start_reload_task(common_taskid, STREAM_TICK, STREAM_TICK_T);
		return;
	}
	tmos_stop_task(common_taskid, STREAM_TICK);
	grey_active = 0;
	if (mode == POWER_OFF)
		return;
	/* back to what was showing (Upstream always resumed the bitmap animation) */
	if (mode == GAME) {
		if (stream_demo)
			demos_resume();
	} else if (mode == MENU) {
		return_to_menu();
	} else if (mode == DOWNLOAD) {
		bt_pairing_refresh();	/* the PIN, or the animation */
	} else {
		start_normal_animation();
	}
}

/* a key was pressed while streaming (button.c): it ends the stream, nothing else */
void stream_key()
{
	streaming_enabled = 0;
	stream_sync();
}

/* 0 [n]: enter, and leave by itself after n half seconds without a frame
 * (once there was one); 1: leave */
uint8_t streaming_setting(uint8_t *params, uint16_t len)
{
	if (len < 1)
		return -2;
	if (params[0] == 0x00) { // enter streaming mode
		if (!streaming_enabled)
			stream_seen = stream_quiet = stream_grey_on = 0;
		stream_limit = len > 1 ? params[1] : 0;
		streaming_enabled = 1;
	} else if (params[0] == 0x01) { // return to normal mode
		streaming_enabled = 0;
	}
	/* before the tasks run (boot): main() looks once they do */
	if (common_taskid != INVALID_TASK_ID)
		tmos_set_event(common_taskid, STREAM_SYNC);
	return 0;
}

uint8_t stream_bitmap(uint8_t *params, uint16_t len)
{
	if (! streaming_enabled) {
		return -1;
	}

	tmos_memcpy(fb, params, min(LED_COLS * 2, len));
	grey_active = stream_grey_on = 0;
	stream_seen = 1;
	stream_quiet = 0;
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
	for (int c = 0; c < LED_COLS; c++)
		for (int p = 0; p < 4; p++) {
			int i = (p * LED_COLS + c) * 2;
			fb_grey[p][c] = params[i] | (params[i + 1] << 8);
		}
	stream_grey_on = stream_seen = 1;
	stream_quiet = 0;
	if (stream_on)	/* else stream_sync() shows it, once the demo is off */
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
static int putchar_small(uint16_t *to, char c, int col, int row)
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
        to[col] = (to[col] & ~(0x1f << row)) | (g[i] << row);
    }
    return x1 - x0 + 1;
}

static void puts_small(uint16_t *to, const char *s, int len, int col, int row)
{
    while (*s && len--) {
        col += putchar_small(to, *s, col, row) + (*s != ' ');
        s++;
    }
}

static void fb_puts_small(char *s, int len, int col, int row)
{
    puts_small((uint16_t *)fb, s, len, col, row);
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

/* The menus: the chosen line is in the middle, with half of the ones before and
 * after it above and below, dimmer. It rolls to the next one. Lists go round;
 * one of two lines doesn't, it would show the same one twice. */
#define ROLL_MS		160
#define ROLL_FRAME_T	(20000 / 625)
#define ROLL_DIM	4	/* the lines above and below: level */
#define ROLL_NAME	12	/* letters */
static struct {
	const char *(*name)(int i);
	int *sel;
	int n;
	const uint16_t (*icons)[9];	/* or NULL */
	int from;		/* 1/256 lines it had left to go at t0 */
	uint32_t t0;
} roll;

/* 9 x 9, to the left of the lines in the main menu and Connect: columns, bit 0 = top */
static const uint16_t menu_icons[MENU_ITEMS_COUNT][9] = {
	{ 0x1ff, 0x101, 0x101, 0x101, 0x1ff, 0x000, 0x0ba, 0x044, 0x038 },	/* Classic */
	{ 0x008, 0x008, 0x01c, 0x07f, 0x01c, 0x048, 0x0e8, 0x042, 0x000 },	/* FancyTxt */
	{ 0x1ff, 0x101, 0x101, 0x17d, 0x139, 0x139, 0x111, 0x101, 0x1ff },	/* Clips */
	{ 0x07c, 0x082, 0x101, 0x101, 0x11d, 0x111, 0x111, 0x082, 0x07c },	/* Clocks */
	{ 0x060, 0x0f8, 0x1bc, 0x110, 0x13f, 0x11e, 0x1bc, 0x0f8, 0x060 },	/* Demos */
	{ 0x0fc, 0x0f6, 0x062, 0x036, 0x03e, 0x02e, 0x076, 0x0fe, 0x0fc },	/* Games */
	{ 0x15f, 0x14e, 0x144, 0x140, 0x14a, 0x14a, 0x14a, 0x14a, 0x14a },	/* Playlist */
	{ 0x044, 0x0e4, 0x1f4, 0x044, 0x044, 0x044, 0x05f, 0x04e, 0x044 },	/* Connect */
	{ 0x078, 0x084, 0x102, 0x100, 0x11f, 0x100, 0x102, 0x084, 0x078 },	/* Off */
};

static const uint16_t connect_icons[][9] = {
	{ 0x000, 0x044, 0x028, 0x010, 0x1ff, 0x0aa, 0x044, 0x000, 0x000 },	/* BT Pairing */
	{ 0x1ff, 0x101, 0x139, 0x139, 0x038, 0x0fe, 0x07c, 0x038, 0x010 },	/* USB-Send */
	{ 0x000, 0x0f8, 0x0ff, 0x0f9, 0x099, 0x0f9, 0x0ff, 0x0f8, 0x000 },	/* Security */
};
/* the screen of Classic's phone, dimmer */
static const uint16_t phone_screen[9] = { 0x000, 0x0fe, 0x0fc, 0x0fe, 0x000, 0x000, 0x000, 0x000, 0x000 };

/* Lights up a line's columns, its top at y in 1/256 rows: in between two rows
 * the light is shared. bright: per row, 1/16 levels */
static void roll_put(uint8_t lv[LED_COLS][LED_ROWS], const uint16_t *cols, int x, int n, int y, const uint8_t *bright)
{
	int y0 = y >> 8, part = y & 255;
	for (int c = 0; c < n; c++)
		for (int r = 0; cols[c] >> r; r++) {
			if (!(cols[c] >> r & 1))
				continue;
			for (int k = 0; k < 2; k++) {
				int row = y0 + r + k;
				if (row < 0 || row >= LED_ROWS)
					continue;
				int l = lv[x + c][row] + (bright[row] * (k ? part : 256 - part) >> 8);
				lv[x + c][row] = l > MENU_LEVEL * 16 ? MENU_LEVEL * 16 : l;
			}
		}
}

static int roll_left(void)
{
	int ms = uptime_ms() - roll.t0, r = ms >= ROLL_MS || ms < 0 ? 0 : (ROLL_MS - ms) * 256 / ROLL_MS;
	return roll.from * (r * r >> 8) * r / 65536;	/* fast at first, lands softly */
}

static void roll_draw(void)
{
	uint8_t lv[LED_COLS][LED_ROWS];		/* 1/16 levels */
	int off = roll_left();

	memset(lv, 0, sizeof(lv));
	for (int k = -3; k <= 3; k++) {
		int i = *roll.sel + k, d = k * 256 - off;
		/* just half a letter of the next ones: 4 rows, and the tail of a g */
		int y = 3 * 256 + d * (d > 0 ? 6 : 5);
		if (roll.n > 2)
			i = (i + 3 * roll.n) % roll.n;
		if (i < 0 || i >= roll.n || y <= -5 * 256 || y >= LED_ROWS * 256)
			continue;
		uint16_t line[LED_COLS];
		uint8_t bright[LED_ROWS];
		const char *s = roll.name(i);
		if (!s)
			continue;
		memset(line, 0, sizeof(line));
		puts_small(line, s, ROLL_NAME, roll.icons ? 10 : 4, 0);
		for (int r = 0; r < LED_ROWS; r++)
			bright[r] = (r >= 3 && r <= 7 ? MENU_LEVEL : (r == 2 || r == 8) && d > -128 && d < 128
					? (MENU_LEVEL + ROLL_DIM) / 2 : ROLL_DIM) * 16;
		roll_put(lv, line, 0, LED_COLS, y, bright);
		if (!roll.icons)
			continue;
		y = 256 + d * LED_ROWS;
		memset(bright, MENU_LEVEL * 16, sizeof(bright));
		roll_put(lv, roll.icons[i], 0, 9, y, bright);
		if (roll.icons == menu_icons && i == MENU_IDX_ANIMATION) {
			memset(bright, ROLL_DIM * 16, sizeof(bright));
			roll_put(lv, phone_screen, 0, 9, y, bright);
		}
	}
	for (int x = 0; x < LED_COLS; x++) {
		uint16_t p[4] = { 0 };
		for (int r = 0; r < LED_ROWS; r++) {
			int l = (lv[x][r] + 8) >> 4;
			for (int b = 0; b < 4; b++)
				p[b] |= (l >> b & 1) << r;
		}
		for (int b = 0; b < 4; b++)
			fb_grey[b][x] = p[b];
	}
	roll_on = 1;
	if (off)
		tmos_start_task(common_taskid, ANI_NEXT_STEP, ROLL_FRAME_T);
}

static void roll_show(const char *(*name)(int i), int *sel, int n)
{
	roll.name = name;
	roll.sel = sel;
	roll.n = n;
	roll.icons = sel == &menu_cursor ? menu_icons : sel == &connect_submenu_sel ? connect_icons : NULL;
	roll.from = 0;
	roll_draw();
}

static void roll_step(int by)
{
	if (!roll.sel)		/* still starting */
		return;
	int was = *roll.sel, left = roll_left();
	*roll.sel = (was + by + roll.n) % roll.n;
	if (roll.n <= 2)
		by = *roll.sel - was;
	left -= by * 256;	/* a press on the way there: on from where it is */
	roll.from = left > 512 ? 512 : left < -512 ? -512 : left;
	roll.t0 = uptime_ms();
	roll_draw();
}

/* KEY1 (top) up, KEY2 (by the USB port) down */
static void roll_up(void)
{
	roll_step(-1);
}

static void roll_down(void)
{
	roll_step(1);
}

/* A list: up and down, choosing, and back to where it's from */
static void roll_keys(void (*up)(void), void (*down)(void), void (*select)(void), void (*back)(void))
{
	btn_onOnePress(KEY1, up);
	btn_onOnePress(KEY2, down);
#if HW_KEY_COUNT == 4
	auxbtn_onOnePress(KEY3, select);
	auxbtn_onOnePress(KEY4, back);
#else
	btn_onLongPress(KEY1, select);
	btn_onLongPress(KEY2, back);
#endif
}

static const char *menu_name(int i)
{
	return menu_labels[i];
}

static void disp_menu()
{
	roll_show(menu_name, &menu_cursor, MENU_ITEMS_COUNT);
}

static void enter_bt_pairing()
{
	mode = DOWNLOAD;
	ble_security_bypass_end();
	/* KEY1 short press used to stay on menu_up, which redrew the menu
	 * while BLE_NEXT_STEP kept drawing the BT animation over it. */
	btn_onOnePress(KEY1, return_to_connect);
	btn_onOnePress(KEY2, NULL);
	btn_onLongPress(KEY1, NULL);
	btn_onLongPress(KEY2, return_to_connect);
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
		auxbtn_onOnePress(KEY4, return_to_connect);
#else
		btn_onLongPress(KEY1, return_to_connect);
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

/* ---- the playlist (playlist.c): clips and clocks taking turns. Its time is a
 * timer of common_tasks, as there is no room for another task. When a clip's
 * time is up it plays on to its end; a clock has none, and changes at once. */
static uint8_t playlist_due;	/* 1: at the end of the clip, 2: now */
static int playlist_id = -1;	/* on show */
static volatile uint8_t playlist_save_req, playlist_play_req;

static void playlist_go(void)
{
	int id = playlist_next();
	playlist_due = 0;
	tmos_clear_event(common_taskid, PLAYLIST_TICK);
	if (id < 0) {		/* nothing left to play: says so */
		return_to_menu();
		menu_cursor = MENU_IDX_PLAYLIST;
		enter_clips_submenu(CLIP_KIND_CLIP);
		return;
	}
	if (id != playlist_id || !demos_shows) {	/* the only one goes on */
		playlist_id = id;
		demos_start_clip(id);
	}
	tmos_start_task(common_taskid, PLAYLIST_TICK, playlist_secs() * 1600);
}

static void playlist_start(void)
{
	demos_stop();
	stop_all_animation();
	mode = GAME;
	playlist_on = 1;
	playlist_id = -1;
	playlist_rewind();
	playlist_go();
}

static void playlist_stop(void)
{
	playlist_on = playlist_due = 0;
	tmos_stop_task(common_taskid, PLAYLIST_TICK);
}

static void playlist_tick(void)
{
	if (!playlist_on)
		return;
	if (stream_on)			/* unseen: later */
		tmos_start_task(common_taskid, PLAYLIST_TICK, 1600);
	else if (playlist_due != 2 && demos_clip_loops())
		playlist_due = 1;
	else
		playlist_go();
}

int playlist_loop_end(void)
{
	if (!playlist_on || !playlist_due)
		return 0;
	playlist_due = 2;
	tmos_set_event(common_taskid, PLAYLIST_TICK);
	return 1;
}

void playlist_skip(void)
{
	playlist_go();
}

void playlist_clip_gone(void)
{
	playlist_id = -1;
	playlist_due = 2;
	tmos_set_event(common_taskid, PLAYLIST_TICK);
}

void playlist_save_later(void)
{
	playlist_save_req = 1;
	tmos_set_event(common_taskid, PLAYLIST_REQ);
}

void pet_take_later(void)
{
	tmos_set_event(common_taskid, PLAYLIST_REQ);
}

int playlist_play_request(void)
{
	if ((mode == GAME && !demos_shows) || mode == POWER_OFF || streaming_enabled)
		return -4;
	playlist_play_req = 1;
	tmos_set_event(common_taskid, PLAYLIST_REQ);
	return 0;
}

static void playlist_requests(void)
{
	pet_take();
	if (playlist_save_req) {
		playlist_save_req = 0;
		playlist_save();
	}
	if (playlist_play_req) {
		playlist_play_req = 0;
		if ((mode == GAME && !demos_shows) || mode == POWER_OFF || streaming_enabled)
			return;
		playlist_start();
		tmos_set_event(common_taskid, BLE_ADV_UPDATE);
	}
}

static void menu_select(){
    /* a list starts at the top; FancyTxt's on the style used last */
    games_submenu_sel = demos_submenu_sel = clips_submenu_sel = connect_submenu_sel = 0;
    switch (menu_cursor) {
        case MENU_IDX_ANIMATION:
            remember_mode(MODE_KIND_ANIMATION, 0);
            mode = NORMAL;
            mode_setup_normal();	/* sets the keys too */
            break;
        case MENU_IDX_CLIPS:
            enter_clips_submenu(CLIP_KIND_CLIP);
            break;
        case MENU_IDX_CLOCKS:
            enter_clips_submenu(CLIP_KIND_CLOCK);
            break;
        case MENU_IDX_PLAYLIST:
            playlist_start();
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
        case MENU_IDX_CONNECT:
            enter_connect_submenu();
            break;
        case MENU_IDX_OFF:
            mode = POWER_OFF;
            poweroff();
            break;
    }
}

static int security_submenu_sel = 0;  // 0 = ENABLE, 1 = DISABLE 

static const char *security_name(int i)
{
    return i ? "Disable" : "Enable";
}

static void security_submenu_select()
{
    badge_cfg.ble_security = (security_submenu_sel == 0) ? 1 : 0;
    cfg_writeflash_def(&badge_cfg);
    ble_security_changed();
    return_to_connect();
}

static void bt_pairing_bypass()
{
    ble_security_bypass();      // let the next client in without pairing
#if HW_KEY_COUNT == 4
    auxbtn_onOnePress(KEY4, return_to_connect);  // restore KEY4 to normal
#else
    btn_onLongPress(KEY1, return_to_connect);    // restore KEY1 long-press to normal
#endif
    start_ble_animation();      // drop PIN display, show BT animation
}

static void enter_security_submenu()
{
    stop_all_animation();
    // cursor starts on current state
    security_submenu_sel = badge_cfg.ble_security ? 0 : 1;
    roll_keys(roll_up, roll_down, security_submenu_select, return_to_connect);
    roll_show(security_name, &security_submenu_sel, 2);
}

/* Connect: with another badge or a phone. All of it comes back here. */
static const char *connect_name(int i)
{
	static const char *labels[] = { "BT Pairing", "USB-Send", "Security" };
	return labels[i];
}

static void connect_submenu_select(void)
{
	if (connect_submenu_sel == 0) {
		enter_bt_pairing();
	} else if (connect_submenu_sel == 1) {
		clips_submenu_sel = 0;
		enter_clips_submenu(LIST_SEND);
	} else {
		enter_security_submenu();
	}
}

static void enter_connect_submenu(void)
{
	stop_all_animation();
	roll_keys(roll_up, roll_down, connect_submenu_select, return_to_menu);
	roll_show(connect_name, &connect_submenu_sel, 3);
}

static void return_to_connect(void)
{
	return_to_menu();
	enter_connect_submenu();
}

// Games submenu: 0 = Pet Blob, 1 = Snake, 2 = Flappy, 3 = Pong
#define GAMES_COUNT 4

static const char *games_name(int i)
{
    static const char *labels[GAMES_COUNT] = { "Pet Blob", "Snake", "Flappy", "Pong" };
    return labels[i];
}

static void games_submenu_select(void)
{
    mode = GAME;
    stop_all_animation();
    switch (games_submenu_sel) {
        case 0:
            demos_start(DEMO_PET);
            break;
        case 1:
            game_start((uint16_t *)fb);
            break;
        case 2:
            flappy_start((uint16_t *)fb);
            break;
        case 3:
            pong_start((uint16_t *)fb);
            break;
    }
}

static void enter_games_submenu(void)
{
    stop_all_animation();

    roll_keys(roll_up, roll_down, games_submenu_select, return_to_menu);
    roll_show(games_name, &games_submenu_sel, GAMES_COUNT);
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
#define DEMOS_MENU_COUNT ((int)(sizeof(demos_menu) / sizeof(demos_menu[0])))

static const char *demos_name(int i)
{
    return demos_menu[i].label;
}

static void demos_submenu_select(void)
{
    mode = GAME;
    stop_all_animation();
    demos_start(demos_menu[demos_submenu_sel].demo);
}

static void enter_demos_submenu(void)
{
    stop_all_animation();

    roll_keys(roll_up, roll_down, demos_submenu_select, return_to_menu);
    roll_show(demos_name, &demos_submenu_sel, DEMOS_MENU_COUNT);
}

/* My Clips and My Clocks: the clip library (userclip.c). It can change under the menu, an
 * upload needs no button press, so each step looks at it afresh. */
static int clips_submenu_kind;	/* CLIP_KIND_* or LIST_SEND */

static int list_count(void)
{
    if (clips_submenu_kind != LIST_SEND)
        return uclips_count(clips_submenu_kind);
    return uclips_count(CLIP_KIND_CLIP) + uclips_count(CLIP_KIND_CLOCK) - builtin_clock_on();
}

static const struct uclip_hdr *list_nth(int i)
{
    if (clips_submenu_kind != LIST_SEND)
        return uclip_nth(clips_submenu_kind, i);
    int n = uclips_count(CLIP_KIND_CLIP);
    /* not the built-in one, which is the first: every badge has it */
    return i < n ? uclip_nth(CLIP_KIND_CLIP, i) : uclip_nth(CLIP_KIND_CLOCK, i - n + builtin_clock_on());
}

/* The screens of USB-Send. Any button leaves them, back to the list. */
void usbsend_show(const char *top, const char *bottom)
{
    roll_on = 0;
    fb_clear();
    fb_puts_small((char *)top, 12, 4, 0);
    fb_puts_small((char *)bottom, 12, 4, 6);
}

static void disp_clips_submenu(void);

static uint8_t usbsend_on;

static void usbsend_leave(void)
{
    usbsend_on = 0;
    usbsend_stop();
    enter_clips_submenu(LIST_SEND);
}

/* What the LEDs would show without the animation of plug.c */
void shown_column(int x, uint8_t *level)
{
	int menu = mode == MENU && menu_ready && !stream_on, lit = menu ? MENU_LEVEL : 15;
	int grey = grey_active || (menu && roll_on);
	for (int y = 0; y < LED_ROWS; y++) {
		level[y] = grey ? 0 : (fb[x] >> y & 1) * lit;
		for (int b = 0; b < 4 && grey; b++)
			level[y] |= (fb_grey[b][x] >> y & 1) << b;
	}
}

int plug_unwanted(void)
{
	return streaming_enabled || (usbsend_on && usbsend_wanted()) || mode == POWER_OFF;
}

/* An upload or a stream over Bluetooth can take the screen meanwhile */
int usbsend_wanted(void)
{
    return mode == MENU && !streaming_enabled;
}

static void usbsend_enter(int id)
{
    btn_onOnePress(KEY1, usbsend_leave);
    btn_onOnePress(KEY2, usbsend_leave);
#if HW_KEY_COUNT == 4
    auxbtn_onOnePress(KEY3, usbsend_leave);
    auxbtn_onOnePress(KEY4, usbsend_leave);
#endif
    btn_onLongPress(KEY1, usbsend_leave);
    btn_onLongPress(KEY2, usbsend_leave);
    usbsend_on = 1;
    if (usbsend_start(id))
        usbsend_leave();
    else
        tmos_set_event(common_taskid, USB_SEND);
}

static const char *clips_name(int i)
{
    const struct uclip_hdr *h = list_nth(i);
    return h ? h->name : NULL;
}

static void disp_clips_submenu(void)
{
    int n = list_count();
    if (!n) {
        usbsend_show(clips_submenu_kind == CLIP_KIND_CLOCK ? "No clocks" : "No clips", "yet");
        return;
    }
    if (clips_submenu_sel >= n)
        clips_submenu_sel = 0;
    roll_show(clips_name, &clips_submenu_sel, n);
}

static void clips_submenu_step(int by)
{
    if (!roll_on || roll.n != list_count())	/* there were none, or it changed */
        disp_clips_submenu();
    if (roll_on)
        roll_step(by);
}

static void clips_submenu_up(void)
{
    clips_submenu_step(-1);
}

static void clips_submenu_nav(void)
{
    clips_submenu_step(1);
}

static void clips_submenu_select(void)
{
    const struct uclip_hdr *h = list_nth(clips_submenu_sel);
    if (!h) {			/* none, or it just went */
        disp_clips_submenu();
        return;
    }
    if (clips_submenu_kind == LIST_SEND) {
        usbsend_enter(h->id);
        return;
    }
    mode = GAME;
    stop_all_animation();
    demos_start_clip(h->id);
}

static void enter_clips_submenu(int kind)
{
    clips_submenu_kind = kind;
    stop_all_animation();

    roll_keys(clips_submenu_up, clips_submenu_nav, clips_submenu_select,
              kind == LIST_SEND ? return_to_connect : return_to_menu);
    disp_clips_submenu();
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

static const char *text_name(int i)
{
    return text_menu[i].label;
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

    roll_keys(roll_up, roll_down, text_submenu_select, return_to_menu);
    roll_show(text_name, &text_submenu_sel, TEXT_MENU_COUNT);
}

void return_to_menu()
{
    playlist_stop();
    demos_stop();
    stop_all_animation();

    mode = MENU;
    menu_ready = 1;
    tmos_set_event(common_taskid, BLE_ADV_UPDATE);
    btn_onOnePress(KEY1, roll_up);
    btn_onOnePress(KEY2, roll_down);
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

/* Out of something that's in a list, shows: SHOWS_*. Back to its line there, also
 * when the badge started with it; the playlist's is in the main menu. */
void return_to_list(int shows)
{
	int id = last_id;	/* of the demo or the clip */
	if (playlist_on)
		shows = SHOWS_PLAYLIST;
	return_to_menu();
	switch (shows) {
	case SHOWS_GAME:	/* the line is still the one chosen; Pet Blob's is 0 */
		menu_cursor = MENU_IDX_GAMES;
		enter_games_submenu();
		break;
	case SHOWS_DEMO:
		menu_cursor = MENU_IDX_DEMOS;
		for (int i = 0; i < DEMOS_MENU_COUNT; i++)
			if (demos_menu[i].demo == id)
				demos_submenu_sel = i;
		enter_demos_submenu();
		break;
	case SHOWS_TEXT:
		menu_cursor = MENU_IDX_TEXT;
		for (int i = 0; i < TEXT_MENU_COUNT; i++)
			if (text_menu[i].demo == id)
				text_submenu_sel = i;
		enter_text_submenu();
		break;
	case SHOWS_CLIP:
	case SHOWS_CLOCK:
		menu_cursor = shows == SHOWS_CLIP ? MENU_IDX_CLIPS : MENU_IDX_CLOCKS;
		clips_submenu_kind = shows == SHOWS_CLIP ? CLIP_KIND_CLIP : CLIP_KIND_CLOCK;
		for (int i = 0; i < list_count(); i++)
			if (list_nth(i)->id == id)
				clips_submenu_sel = i;
		enter_clips_submenu(clips_submenu_kind);
		break;
	case SHOWS_PLAYLIST:
		menu_cursor = MENU_IDX_PLAYLIST;
		disp_menu();
	}
}

/* Sleep up to ms, polling the keys. Returns 1 (after the key is released)
 * if one was pressed, so the charging screen can be left. *up counts how
 * long the keys have been up: the press that switched the badge on may still
 * be held, and only one after that counts. */
#define KEYS_UP_MS 50
static int wait_or_key(int ms, int *up)
{
	uint32_t t0 = uptime_ms();
	while ((int)(uptime_ms() - t0) < ms) {
		if (!isPressed(KEY1) && !isPressed(KEY2)) {
			if (*up < KEYS_UP_MS)
				*up += 10;
		} else if (*up < KEYS_UP_MS) {
			*up = 0;
		} else {
			while (isPressed(KEY1) || isPressed(KEY2))
				DelayMs(10);
			return 1;
		}
		DelayMs(10);
	}
	return 0;
}

/* In the 4x6 font: two lines and a gap are just the 11 rows */
static void batt_puts(const char *s, int col, int row)
{
	for (; *s; s++) {
		for (unsigned k = 0; k < FONT4X6_N; k++) {
			if (font4x6[k].c != *s)
				continue;
			for (int i = 0; i < font4x6[k].w && col < LED_COLS; i++)
				fb[col++] |= font4x6[k].col[i] << row;
			col++;
			break;
		}
	}
}

/* Right of the battery icon: its voltage on top, the firmware's version
 * below: 29 columns, just what's left with an empty one after the icon. */
static void disp_batt_text(int raw)
{
	int mv = batt_raw2mv(raw);
	char v[6] = { '0' + (mv / 1000) % 10, '.', '0' + (mv / 100) % 10,
	              '0' + (mv / 10) % 10, 'V', 0 };
	char f[] = { 'F', 'W', ':', '4', 'b', '0' + FW_BUILD / 100 % 10,
	             '0' + FW_BUILD / 10 % 10, '0' + FW_BUILD % 10, 0 };
	for (int c = 14; c < LED_COLS; c++)
		fb[c] = 0;
	batt_puts(v, 15, 0);
	batt_puts(f, 15, 6);
}

/* What's in fb in grey levels, all lit but the inside of the battery (the
 * icon is at column 1, row 2) */
#define BATT_PULSE_MS 2000
static void batt_show(int inside)
{
	for (int x = 0; x < LED_COLS; x++) {
		uint8_t lv[LED_ROWS];
		for (int y = 0; y < LED_ROWS; y++)
			lv[y] = !(fb[x] >> y & 1) ? 0
				: x >= 2 && x <= 11 && y >= 3 && y <= 7 ? inside : 15;
		vis_put_column(x, lv, LED_ROWS);
	}
	grey_active = 1;
}

/* What the battery symbol shows. A full battery reads 4.18 to 4.20 V, so
 * full starts just below that (BATT_FULL_MV), and readings within BATT_WOBBLE_MV of the one
 * shown don't count: the bars don't jump back and forth. */
#define BATT_WOBBLE_MV 30
static int batt_symbol_percent(int raw, int *shown)
{
	int d = batt_raw2mv(raw) - batt_raw2mv(*shown);
	if (*shown < 0 || d >= BATT_WOBBLE_MV || d <= -BATT_WOBBLE_MV)
		*shown = raw;
	return batt_raw2percent(*shown);
}

/* 15 down to 1 and back, slower at both ends */
static int batt_pulse(uint32_t ms)
{
	int t = (int)(ms % BATT_PULSE_MS) * 512 / BATT_PULSE_MS - 256;
	if (t < 0)
		t = -t;
	return 1 + ((t * t * (768 - 2 * t) >> 16) * 14 + 128) / 256;
}

/* The boot charging screen holds up everything after it, BLE included, so
 * it gives up on its own after badge_cfg.charging_screen_s (a key press still
 * skips it). 0 skips it altogether, 255 waits for a key press like upstream
 * did (BLE stays off until then). */
#define CHARGING_SCREEN_UNTIL_KEY 255
static void disp_charging()
{
	int up = 0, charging = 0, shown = -1;
	int ms = badge_cfg.charging_screen_s * 1000;
	uint32_t t0 = uptime_ms(), t, read = 0;
	int forever = badge_cfg.charging_screen_s == CHARGING_SCREEN_UNTIL_KEY;
	if (ms == 0)
		return;
	/* As long on battery, or with a full one, as while charging: only the
	 * battery pulses or not. (It used to leave after 0.5 s then.) */
	while ((t = uptime_ms() - t0) < (uint32_t)ms || forever) {
		if (!read || t - read >= 500) {
			int raw = batt_raw();
			int percent = batt_symbol_percent(raw, &shown);
			read = t ? t : 1;
			charging = charging_status();
			if (charging && percent >= 0 && percent < 10)
				percent = 10;	/* one bar, to have one to pulse */
			disp_bat_stt(percent, 1, 2);
			/* replaces the FOSSASIA animation + version string */
			disp_batt_text(raw);
		}
		batt_show(charging ? batt_pulse(t) : 15);
		if (wait_or_key(20, &up))
			break;
	}
	fb_clear();
	fb_lock = 0;	/* not in the main loop yet */
	grey_active = 0;
}

/* The first thing shown, if it's on, then the charging screen. A button skips
 * it. A picture of one's own (flash_splash_screen over USB or Bluetooth)
 * scrolls by instead. */
static void startup_animation(void)
{
	xbm_t spl = {
		.bits = &(badge_cfg.splash_bm_bits),
		.w = badge_cfg.splash_bm_w,
		.h = badge_cfg.splash_bm_h,
		.fh = badge_cfg.splash_bm_fh,
	};
	if (!badge_cfg.splash_speedT)
		return;
	if (spl.w != splash.w || spl.h != splash.h
	    || memcmp(badge_cfg.splash_bm_bits, splash.bits, ALIGN_1BYTE(splash.w) * splash.h)) {
		play_splash(&spl, 0, 0, badge_cfg.splash_speedT);
		return;
	}
	int up = 0;
	uint32_t t0 = uptime_ms();
	while (startup_frame(uptime_ms() - t0)) {
		grey_active = 1;
		if (wait_or_key(10, &up))
			break;
	}
	fb_clear();
	fb_lock = 0;	/* not in the main loop yet */
	grey_active = 0;
}

static void low_batt_off()
{
	streaming_enabled = 0;
	plug_stop();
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
 *  - the last display mode chosen (ANIMATION, a text style, a demo, a clip
 *    or clock by its id), so the badge boots back into it
 *  - the overlay drawn over the demos and clips (badgetool 'overlay'), in
 *    the format demos.c reads, see overlay_blob_check(), and whether KEY2
 *    last showed or hid it
 *  - what the clock needs across power-off (rtc.c) */
#define PERSIST_OFFS     (0x7E00)
#define LAST_MODE_MAGIC  (0x4C)	/* 'L' */
#define OVERLAY_MAGIC    (0x52)	/* 'R': v4, each item with its x, y and outline */
#define OVERLAY_SHOWN    (0x53)	/* 'S' in ov_shown: KEY2 last showed it */
#define OVERLAY_REMOVED  (0x54)	/* or: an app took it off (v57+), so no ov_default */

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
	if (playlist_on && kind == MODE_KIND_CLIP) {	/* not each of them */
		kind = MODE_KIND_PLAYLIST;
		id = 0;
	}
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
	persist_save_later();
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
	persist.p.ov_shown = !len ? OVERLAY_REMOVED : overlay_shown ? OVERLAY_SHOWN : 0;
	persist_write();
}

/* the same, from the task soon (any context, also while it boots) */
static volatile uint8_t save_waits;
void persist_save_later()
{
	if (common_taskid == INVALID_TASK_ID)
		save_waits = 1;		/* main() sets the event */
	else
		tmos_set_event(common_taskid, PERSIST_SAVE);
}

/* The overlay of a badge that never had one, hidden until KEY2 shows it:
 *   badgetool.py overlay "qr.ax/badge"
 * The apps know its text: OV_DEFAULT in badgetool.py and the web app. */
static const uint8_t ov_default[] = {
	0x08, 0x01, 0x00, 0x00, 0x00, 0x29, 0x05, 0x01, 0x00, 0x00, 0x00, 0x29,
	0x0e, 0x00, 0x0a, 0x00, 0x1e, 0x00, 0x00, 0x00, 0x0e, 0x00, 0x02, 0x00,
	0x02, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x04, 0x00, 0x0a, 0x00,
	0x0e, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x04, 0x00, 0x0a, 0x00, 0x00, 0x00,
	0x08, 0x00, 0x06, 0x00, 0x01, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x0a, 0x00,
	0x0e, 0x00, 0x00, 0x00, 0x04, 0x00, 0x0a, 0x00, 0x0e, 0x00, 0x00, 0x00,
	0x0e, 0x00, 0x0a, 0x00, 0x0f, 0x00, 0x00, 0x00, 0x16, 0x00, 0x16, 0x00,
	0x1e, 0x00, 0x00, 0x00, 0x0e, 0x00, 0x0e, 0x00, 0x0a, 0x00
};
_Static_assert(sizeof(ov_default) <= OVERLAY_BLOB_MAX, "overlay");

/* Read the page, let the clock correct for the time off, and take over the
 * overlay. Before anything is shown: over USB the time or an overlay can come
 * while the badge still boots, and this would undo it. */
static void persist_load()
{
	struct persist *p = &persist.p;
	EEPROM_READ(PERSIST_OFFS, persist.w, sizeof(persist.w));
	rtc_boot(&p->clock);
	if (p->ov_magic == OVERLAY_MAGIC && p->ov_len <= OVERLAY_BLOB_MAX
	    && p->ov_check == blob_check(p->ov_blob, p->ov_len)
	    && overlay_blob_check(p->ov_blob, p->ov_len)) {
		overlay_blob_len = p->ov_len;
		overlay_shown = p->ov_shown == OVERLAY_SHOWN;
	} else if (p->ov_magic == OVERLAY_MAGIC && !p->ov_len
		   && p->ov_shown == OVERLAY_REMOVED) {
		overlay_blob_len = 0;
	} else {	/* none so far, or an older format */
		memcpy(p->ov_blob, ov_default, sizeof(ov_default));
		overlay_blob_len = sizeof(ov_default);
		overlay_shown = 0;
	}
}

/* Boot into the remembered mode; ANIMATION if there is none (or it no longer
 * exists: a clip that was removed) */
static void boot_last_mode(int first_start)
{
	struct persist *p = &persist.p;	/* loaded by persist_load() */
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
		if (last_kind == MODE_KIND_CLIP && uclip_by_id(last_id)) {
			mode = GAME;
			demos_start_clip(last_id);
			return;
		}
		if (last_kind == MODE_KIND_PLAYLIST) {
			playlist_start();
			return;
		}
	} else if (first_start) {	/* our own messages, in Wave */
		mode = GAME;
		demos_start(DEMO_TXT_WAVE);
		remember_mode(MODE_KIND_DEMO, DEMO_TXT_WAVE);
		return;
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
	playlist_stop();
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
 * the Nth set bit of slots_loaded. Leaving the menu works
 * like return_to_menu() does; leaving BT-PAIRING like an upload does. */
static void show_slot_now()
{
	if (mode == GAME || mode == POWER_OFF || streaming_enabled)
		return;

	stop_all_animation();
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
        /* Always go back to the normal display. Upstream showed a
         * "BLUETOOTH OFF" screen and then called return_to_menu(), which
         * left the badge sitting in the menu after every upload, and also
         * tore down the BLE link we want kept alive for streaming.
         * But a text style stays, with the new messages. */
        if (demos_shows == SHOWS_TEXT) {
            demos_stop();
            reload_bmlist();	/* it drew from the old ones */
            bmlist_gohead();
            demos_resume();
        } else {
            if (demos_shows)
                demos_stop();
            mode_setup_normal();
        }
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
	btn_onOnePress(KEY1, roll_up);
	btn_onOnePress(KEY2, roll_down);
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
	uint32_t usb = usb_irq_hold();	/* it sets the clock, too */
	persist_load();
	usb_irq_release(usb);
	startup_animation();
	in_charging_screen = 1;
	disp_charging();
	in_charging_screen = 0;

	usb = usb_irq_hold();
	int first_start = data_defaults();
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
	PFIC_SetPriority(TMR3_IRQn, 0x80);	/* the buttons, 100 times a second */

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
	pet_load();
	playlist_load();	/* before uclip_init(): from then on clips can be removed */
	uclip_init();
	stop_all_animation();

	/* Boot straight into the last display mode (the text slots at first)
	 * instead of the menu. */
	boot_last_mode(first_start);
	if (save_waits)
		persist_save_later();
	if (streaming_enabled)	/* asked for during the boot */
		tmos_set_event(common_taskid, STREAM_SYNC);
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
		static uint8_t stepping;
		int menu = mode == MENU && menu_ready && !stream_on && !grey_active && !plug_on;
		if (grey_active || menu || plug_on) {
			/* first, so a step that takes too long only comes late */
			TMR0_ClearITFlag(TMR0_3_IT_CYC_END);
			/* xorshift16: the radio-friendly jitter, on the dark step */
			lfsr ^= lfsr << 7;
			lfsr ^= lfsr >> 9;
			lfsr ^= lfsr << 8;
			grey_step(menu && !roll_on ? &fb : plug_on ? fb_plug : fb_grey, menu && !roll_on ? MENU_LEVEL : 0,
					badge_cfg.led_brightness,
					!menu && cfg_brighter(), !stepping,
					(int)(lfsr & 255) - 128);
			stepping = 1;
			return;
		}
		if (stepping) {
			leds_releaseall();
			stepping = 0;
			i = -1;
		}
		i++;
		if ((i >> 1) >= LED_COLS)	/* 22 double columns x 4 ticks */
			i = 0;
		state = i&3;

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
