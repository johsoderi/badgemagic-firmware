#include "ngctrl.h"
#include "demos.h"
#include "rtc.h"
#include "userclip.h"
#include "playlist.h"
#include "pet.h"
#include "textstore.h"
#include "bootloader.h"
uint8_t overlay_read_cmd(uint8_t *val, uint16_t len);

#include "CH58xBLE_LIB.h"
#include "CH583SFR.h"

#include "ble/profile.h"
#include "ble/setup.h"
#include "power.h"
#include "debug.h"
#include "config.h"
#include "leddrv.h"
#include "legacyctrl.h"
#include "usb/usb.h"

/* Replies go back the way the request came in: HID, CDC or BLE (f056) */
static void (*ng_reply)(uint8_t *buf, uint8_t len) = hiddev_reply;

/* for handlers in other files (userclip.c): reply the way this command came */
void ng_send_reply(uint8_t *buf, uint8_t len)
{
	ng_reply(buf, len);
}

/* Set while a USB frame is being handled (in the USB ISR). The BLE PIN and
 * the security switch are only changed from USB: whoever has the badge on a
 * cable has it in hand anyway. */
static volatile uint8_t ng_from_usb;

// TODO: Some of configs can be added, just listing:
// - Remote brighness adjusting
// - Upload bitmap to ram

uint8_t next_packet(uint8_t *val, uint16_t len)
{
	PRINT(__func__);
	PRINT(": to be implemented\n");
	return 0;
}

static void cfg_reset_rx(uint8_t *state, uint16_t len)
{
	badge_cfg.reset_rx = !!state[0];
}

inline static void __poweroff(uint8_t *val, uint16_t len)
{
	poweroff();
}

inline static void __reset(uint8_t *val, uint16_t len)
{
	SYS_ResetExecute();
}

// Power off, reset after bitmap received.
uint8_t power_setting(uint8_t *val, uint16_t len)
{
	PRINT(__func__);
	PRINT("\n");

	if (len < 1) return -2;
	const void (*ble_lut[])(uint8_t *, uint16_t) = {
		__poweroff,
		cfg_reset_rx,
		__reset,
	};

	uint8_t fn = val[0];
	if (fn >= (sizeof(ble_lut) / sizeof(ble_lut[0])))
		return -1;

	ble_lut[fn](&val[1], len - 1);
	return 0;
}

static void cfg_ble_devname(uint8_t *name, uint16_t len)
{
	if (len > sizeof(badge_cfg.ble_devname))
		len = sizeof(badge_cfg.ble_devname);
	tmos_memset(badge_cfg.ble_devname, 0, sizeof(badge_cfg.ble_devname));
	tmos_memcpy(badge_cfg.ble_devname, name, len);
}

static void cfg_ble_alwayon(uint8_t *val, uint16_t len)
{
	badge_cfg.ble_always_on = val[0] != 0;
}

/* always-on, adv name
Screen off/on can be archived by entering/leaving streaming mode
 */
uint8_t ble_setting(uint8_t *val, uint16_t len)
{
	PRINT(__func__);
	PRINT("\n");

	if (len < 1) return -2;
	const void (*ble_lut[])(uint8_t *, uint16_t) = {
		cfg_ble_alwayon,
		cfg_ble_devname
	};

	uint8_t fn = val[0];
	if (fn >= (sizeof(ble_lut) / sizeof(ble_lut[0])))
		return -1;

	ble_lut[fn](&val[1], len - 1);

	return 0;
}

uint8_t flash_splash_screen(uint8_t *val, uint16_t len)
{
	PRINT(__func__);
	PRINT("\n");
	
	if (len < 3) return -4;
	uint8_t w = val[0];
	uint8_t h = val[1];
	uint8_t fh = val[2];
	uint8_t sz = len - 3;

	if (w > SPLASH_MAX_WIDTH)
		return -1;
	if (h > SPLASH_MAX_HEIGHT)
		return -2;
	if (sz > SPLASH_MAX_SIZE)
		return -3;

	tmos_memset(badge_cfg.splash_bm_bits, 0, sizeof(badge_cfg.splash_bm_bits));
	tmos_memcpy(badge_cfg.splash_bm_bits, &val[3], sz);
	badge_cfg.splash_bm_w = w;
	badge_cfg.splash_bm_h = h;
	badge_cfg.splash_bm_fh = fh;

	return 0;
}

uint8_t save_cfg(uint8_t *val, uint16_t len)
{
	PRINT(__func__);
	PRINT("\n");
	return (uint8_t)cfg_writeflash_def(&badge_cfg);
}

uint8_t load_fallback_cfg(uint8_t *val, uint16_t len)
{
	PRINT(__func__);
	PRINT("\n");
	uint8_t sec = badge_cfg.ble_security;
	uint32_t key = badge_cfg.ble_passkey;
	cfg_fallback(&badge_cfg);
	if (!ng_from_usb) {
		badge_cfg.ble_security = sec;
		badge_cfg.ble_passkey = key;
	}
	ble_link_changed();
	return 0;
}

static uint8_t cfg_splash_speed(uint8_t *val, uint16_t len)
{
	PRINT(__func__);
	PRINT("\n");

	if (len < 2) return -2;
	/* byte by byte: over BLE val sits at an odd address, and a misaligned
	 * 16-bit load faults on this core and resets the badge */
	uint16_t ms = val[0] | (val[1] << 8);
	if (ms < SPLASH_MIN_SPEED_T)
		return -1;

	badge_cfg.splash_speedT = ms;
	return 0;
}

/* Seconds the boot charging screen stays up, 0 = skip it, 255 = until a key
 * press. Save to keep. */
static uint8_t cfg_charging_screen(uint8_t *val, uint16_t len)
{
	if (len < 1) return -2;
	badge_cfg.charging_screen_s = val[0];
	return 0;
}

static uint8_t cfg_led_brightness(uint8_t *val, uint16_t len)
{
	PRINT(__func__);
	PRINT("\n");

	uint8_t lvl = val[0];
	if (lvl >= BRIGHTNESS_LEVELS)
		return -2;

	badge_cfg.led_brightness = lvl;
	return 0;
}

/* val: year_lo year_hi month day hour minute second. The RTC keeps running
 * across resets as long as the battery holds, see tmos_clockInit(). */
static uint8_t cfg_set_time(uint8_t *val, uint16_t len)
{
	if (len < 7) return -2;
	uint16_t y = val[0] | (val[1] << 8);
	if (y < 2020 || y > 2099 || val[2] < 1 || val[2] > 12 || val[3] < 1 || val[3] > 31
	    || val[4] > 23 || val[5] > 59 || val[6] > 59)
		return -1;
	/* optional: milliseconds (u16) at 7 */
	uint16_t ms = len >= 9 ? val[7] | (val[8] << 8) : 0;
	return rtc_set_ms(y, val[2], val[3], val[4], val[5], val[6], ms) ? -3 : 0;
}

/* Replies with one 64-byte report: 'B' 'A' 'T' raw_lo raw_hi mv_lo mv_hi
 * charging, chip temperature in 0.1 C as int16 (8, 9), 1 at 10 = the
 * temperature is there (older firmware: zero padded). Over BLE as f056
 * notifications, see ng_notify_reply(). */
static uint8_t cfg_battery(uint8_t *val, uint16_t len)
{
	int raw = batt_raw();
	int mv = batt_raw2mv(raw);
	int t = chip_temp_dC();
	uint8_t r[64] = { 'B', 'A', 'T', raw & 0xff, raw >> 8, mv & 0xff, mv >> 8,
	                  (uint8_t)charging_status(), t & 0xff, (t >> 8) & 0xff, 1 };
	rtc_boot_report(&r[11]);	/* v71 */
	ng_reply(r, sizeof(r));
	return 0;
}

extern volatile int mode;
extern volatile int streaming_enabled;
extern volatile int in_charging_screen;

/* Everything the badge can tell about itself, as one 64-byte HID IN report
 * (layout v3, little endian; badgetool.py parses it):
 *  0 'STA'  3 layout version  4 ble_always_on  5 led_brightness
 *  6 splash_speedT u16  8 reset_rx  9 ble_security  10 ble_devname[20]
 * 30 year u16  32 mon  33 day  34 hour  35 min  36 sec
 * 37 batt raw u16  39 batt mV u16  41 charging  42 mode
 * 43 flags: bit0 streaming, bit1 still on the boot charging screen,
 *    bits 2-4 what mode 4 is showing: SHOWS_* in demos.h (0 = before v48),
 *    bit 5 the greys: 0 better, 1 brighter (v53),
 *    bit 6 no animation when power is plugged in (v100)
 * 44 VERSION, NUL padded (truncated to 18 chars)
 * 62 the board, see bootloader.h (new in v3)
 * 63 charging screen seconds (new in v2; v1 allowed 20 version chars, but
 *    readers stop at the NUL, so v1 readers keep working) */
static uint8_t cfg_status(uint8_t *val, uint16_t len)
{
	uint8_t r[64] = { 'S', 'T', 'A', 3 };
	uint16_t y, mo, d, h, mi, sec;
	int raw = batt_raw();
	int mv = batt_raw2mv(raw);

	r[4] = badge_cfg.ble_always_on;
	r[5] = badge_cfg.led_brightness;
	r[6] = badge_cfg.splash_speedT & 0xff;
	r[7] = badge_cfg.splash_speedT >> 8;
	r[8] = badge_cfg.reset_rx;
	r[9] = badge_cfg.ble_security;
	tmos_memcpy(&r[10], badge_cfg.ble_devname, 20);
	rtc_get_time(&y, &mo, &d, &h, &mi, &sec);
	r[30] = y & 0xff; r[31] = y >> 8;
	r[32] = mo; r[33] = d; r[34] = h; r[35] = mi; r[36] = sec;
	r[37] = raw & 0xff; r[38] = raw >> 8;
	r[39] = mv & 0xff; r[40] = mv >> 8;
	r[41] = charging_status();
	r[42] = mode;
	r[43] = (streaming_enabled ? 1 : 0) | (in_charging_screen ? 2 : 0)
	        | (mode == 4 ? (playlist_on ? SHOWS_PLAYLIST : demos_shows ? demos_shows : SHOWS_GAME) << 2 : 0)
	        | (cfg_brighter() ? 32 : 0)
	        | (cfg_plug_shown() ? 0 : 64);
	const char *v = VERSION;
	for (int i = 0; i < 18 && v[i]; i++)
		r[44 + i] = v[i];
	r[62] = FW_BOARD;
	r[63] = badge_cfg.charging_screen_s;
	ng_reply(r, sizeof(r));
	return 0;
}

/* 0 = open, 1 = clients must pair with the PIN. Saved and applied at once. */
static uint8_t cfg_security(uint8_t *val, uint16_t len)
{
	if (!ng_from_usb) return -3;
	if (len < 1) return -2;
	badge_cfg.ble_security = val[0] != 0;
	cfg_writeflash_def(&badge_cfg);
	ble_security_changed();
	return 0;
}

/* No payload: replies 'P' 'I' 'N' passkey u32 LE, security, bond count.
 * passkey u32 LE: sets the PIN (0..999999), saved at once. Every bond made
 * with the old PIN is erased, so all devices pair again with the new one. */
static uint8_t cfg_passkey(uint8_t *val, uint16_t len)
{
	if (!ng_from_usb) return -3;
	if (len == 0) {
		uint32_t k = badge_cfg.ble_passkey;
		uint8_t r[64] = { 'P', 'I', 'N', k & 0xff, (k >> 8) & 0xff,
		                  (k >> 16) & 0xff, k >> 24, badge_cfg.ble_security,
		                  ble_bond_count() };
		ng_reply(r, sizeof(r));
		return 0;
	}
	if (len < 4) return -2;
	uint32_t k = val[0] | (val[1] << 8) | ((uint32_t)val[2] << 16)
	             | ((uint32_t)val[3] << 24);
	if (k > BLE_PASSKEY_MAX) return -1;
	badge_cfg.ble_passkey = k;
	cfg_writeflash_def(&badge_cfg);
	ble_forget_bonds();
	ble_security_changed();
	return 0;
}

static uint8_t cfg_forget_bonds(uint8_t *val, uint16_t len)
{
	if (!ng_from_usb) return -3;
	ble_forget_bonds();
	return 0;
}

/* val: slot 0..7. Leaves the menu or BT-PAIRING and shows that
 * slot; nothing is saved. No payload = only ask which slots are filled.
 * Replies 'S' 'L' 'T' result filled-mask (bit i = slot i), because over USB
 * there is no ack: result 0 = ok, 0xff (-1) = slot empty or > 7,
 * 0xfc (-4) = busy (game, stream or off). */
static uint8_t cfg_show_slot(uint8_t *val, uint16_t len)
{
	uint8_t ret = len < 1 ? 0 : show_slot_request(val[0]);
	uint8_t r[64] = { 'S', 'L', 'T', ret, slots_filled() };
	ng_reply(r, sizeof(r));
	return ret;
}

/* Bluetooth link settings, in Bluetooth units (little endian):
 *   conn_min u16, conn_max u16 (1.25 ms), latency u16, timeout u16 (10 ms),
 *   adv_min u16, adv_max u16 (0.625 ms), tx power int8 (dBm)
 * 13 bytes = set all of them; they take effect at once (a connected client
 * is asked for the new connection parameters) and are kept with 'save'.
 * The power is rounded down to the radio's next step. No payload = only ask.
 * Replies 'L' 'N' 'K' result, the 13 bytes as now set (4..16), then
 * connected (17), and the interval u16 (18), latency u16 (20) and timeout
 * u16 (22) the client granted. result 0 = ok, 0xf0 (-16) = payload too
 * short, 0xff..0xfa (-1..-6) = ble_link_check() refused the values. */
static uint8_t cfg_ble_link(uint8_t *val, uint16_t len)
{
	int8_t ret = 0;
	if (len > 0 && len < 13) {
		ret = -16;
	} else if (len >= 13) {
		/* byte by byte: over BLE val sits at an odd address */
		ble_link_t c;
		c.conn_min = val[0] | (val[1] << 8);
		c.conn_max = val[2] | (val[3] << 8);
		c.conn_latency = val[4] | (val[5] << 8);
		c.conn_timeout = val[6] | (val[7] << 8);
		c.adv_min = val[8] | (val[9] << 8);
		c.adv_max = val[10] | (val[11] << 8);
		c.tx_dbm = ble_tx_round((int8_t)val[12]);
		ret = ble_link_check(&c);
		if (ret == 0) {
			badge_cfg.ble_link = c;
			ble_link_changed();
		}
	}

	uint8_t r[64] = { 'L', 'N', 'K', (uint8_t)ret };
	uint16_t f[] = { badge_cfg.ble_link.conn_min, badge_cfg.ble_link.conn_max,
	                 badge_cfg.ble_link.conn_latency, badge_cfg.ble_link.conn_timeout,
	                 badge_cfg.ble_link.adv_min, badge_cfg.ble_link.adv_max };
	for (int i = 0; i < 6; i++) {
		r[4 + 2 * i] = f[i] & 0xff;
		r[5 + 2 * i] = f[i] >> 8;
	}
	r[16] = (uint8_t)badge_cfg.ble_link.tx_dbm;
	uint16_t iv = 0, lat = 0, to = 0;
	r[17] = ble_link_info(&iv, &lat, &to);
	r[18] = iv & 0xff; r[19] = iv >> 8;
	r[20] = lat & 0xff; r[21] = lat >> 8;
	r[22] = to & 0xff; r[23] = to >> 8;
	ng_reply(r, sizeof(r));
	return (uint8_t)ret;
}

/* 11: the first overlay format (pixels only), no longer taken */
static uint8_t cfg_overlay_v1(uint8_t *val, uint16_t len)
{
	return -1;
}

/* 12: the overlay over the demos and clips, as described at
 * overlay_blob_check() in demos.c; no payload removes it. Kept across
 * power-off, apart from the messages. No reply. */
static uint8_t cfg_overlay(uint8_t *val, uint16_t len)
{
	return overlay_set(val, len);
}

/* 18 'G' 'O', USB only: restart into the chip's bootloader. No reply. */
static uint8_t bootloader_cmd(uint8_t *val, uint16_t len)
{
	if (!ng_from_usb) return -3;
	if (len != 2 || val[0] != 'G' || val[1] != 'O') return -2;
	bootloader_request();
	return 0;
}

/* 19 n: the greys, GREY_BETTER or GREY_BRIGHTER. Save to keep. No reply. */
static uint8_t cfg_grey(uint8_t *val, uint16_t len)
{
	if (len < 1 || val[0] > GREY_BRIGHTER) return -2;
	badge_cfg.grey_brighter = val[0] | (cfg_plug_shown() ? 0 : CFG_PLUG_OFF);
	return 0;
}

/* 22 n: 1 = an animation when power is plugged in, 0 = none. Save to keep. */
static uint8_t cfg_plug(uint8_t *val, uint16_t len)
{
	if (len < 1 || val[0] > 1) return -2;
	badge_cfg.grey_brighter = (cfg_brighter() ? GREY_BRIGHTER : GREY_BETTER) | (val[0] ? 0 : CFG_PLUG_OFF);
	return 0;
}

uint8_t misc(uint8_t *val, uint16_t len)
{
	PRINT(__func__);
	PRINT("\n");
	
	if (len < 1) return -2;
	const uint8_t (*misc_cmd[])(uint8_t *, uint16_t) = {
		cfg_splash_speed,
		cfg_led_brightness,
		cfg_set_time,
		cfg_battery,
		cfg_status,
		cfg_charging_screen,
		cfg_security,
		cfg_passkey,
		cfg_forget_bonds,
		cfg_show_slot,
		cfg_ble_link,
		cfg_overlay_v1,	/* 11 */
		cfg_overlay,	/* 12 */
		uclip_cmd,	/* 13: the clip library, see userclip.c */
		slots_read_cmd,	/* 14: read the messages back, see textstore.c */
		texts_cmd,	/* 15: the texts they were made from */
		overlay_read_cmd,	/* 16: read the overlay back (main.c) */
		ovtexts_cmd,	/* 17: the texts it was made from */
		bootloader_cmd,	/* 18: into the chip's bootloader, for an update */
		cfg_grey,	/* 19 */
		playlist_cmd,	/* 20: see playlist.c */
		pet_cmd,	/* 21: see pet.c */
		cfg_plug,	/* 22 */
	};

	uint8_t fn = val[0];
	if (fn >= (sizeof(misc_cmd) / sizeof(misc_cmd[0])))
		return -1;

	return misc_cmd[fn](&val[1], len - 1);
}

/* TODO: add a way to read configs */
const uint8_t (*cmd_lut[])(uint8_t *val, uint16_t len) = {
	next_packet, // Unsure if we need this
	power_setting,
	streaming_setting,
	stream_bitmap,
	ble_setting,
	flash_splash_screen,
	save_cfg,
	load_fallback_cfg,
	misc,
	stream_grey,	/* 0x09 */
};

#define CMD_LUT_LEN (sizeof(cmd_lut) / sizeof(cmd_lut[0]))

/* ng protocol over USB (HID + CDC).
 *
 * The legacy protocol claims any transfer starting with the "wang" magic, so we only
 * take packets carrying our own magic, and only while legacy is idle:
 *
 *   'N' 'G' len_lo len_hi payload[len]
 *
 * A payload can span several USB packets -- HID reports are 64 bytes and a
 * full 44x11 frame is 88 -- so reassemble before handing it to ng_parse().
 */
#define NG_USB_HDR_LEN  4
#define NG_USB_BUF_SIZE 400	/* a grey frame is 1 + 352 bytes */

static uint8_t  ng_usb_buf[NG_USB_BUF_SIZE];
static uint16_t ng_usb_expect;
static uint16_t ng_usb_have;

/* Feed one USB packet (or the start of one) into the reassembler and return
 * how many bytes of it were used. A frame in progress is marked by
 * ng_usb_expect, not ng_usb_have, so a packet holding only a header counts. */
static uint16_t ng_usb_feed(uint8_t *buf, uint16_t len)
{
	uint16_t used = 0;

	if (ng_usb_expect == 0) {
		if (legacy_usb_busy() || len < NG_USB_HDR_LEN
		    || buf[0] != 'N' || buf[1] != 'G') {
			legacy_usb_rx(buf, len);
			return len;
		}

		ng_usb_expect = buf[2] | (buf[3] << 8);
		if (ng_usb_expect > NG_USB_BUF_SIZE)
			ng_usb_expect = 0;
		if (ng_usb_expect == 0)
			return len;

		buf += NG_USB_HDR_LEN;
		len -= NG_USB_HDR_LEN;
		used = NG_USB_HDR_LEN;
	}

	if (len > ng_usb_expect - ng_usb_have)
		len = ng_usb_expect - ng_usb_have;
	tmos_memcpy(ng_usb_buf + ng_usb_have, buf, len);
	ng_usb_have += len;
	used += len;

	if (ng_usb_have < ng_usb_expect)
		return used;

	ng_parse(ng_usb_buf, ng_usb_expect);
	ng_usb_have = 0;
	ng_usb_expect = 0;
	return used;
}

/* HID: one frame per report, the rest of a report after a frame is padding */
int ng_usb_rx(uint8_t *buf, uint16_t len)
{
	/* The USB ISR can land in the middle of a BLE command: put its reply
	 * route back afterwards */
	void (*prev)(uint8_t *, uint8_t) = ng_reply;
	ng_reply = hiddev_reply;
	ng_from_usb = 1;
	ng_usb_feed(buf, len);
	ng_from_usb = 0;
	ng_reply = prev;
	return 0;
}

/* CDC is a byte stream: the host packs frames back to back, so a packet can
 * end one frame and start the next, and a header can be split between two
 * packets. Keep feeding until the packet is used up. */
static void ng_cdc_feed(uint8_t *buf, uint16_t len)
{
	static uint8_t hdr[NG_USB_HDR_LEN];
	static uint16_t hdr_have;

	while (len) {
		if (ng_usb_expect == 0 && !legacy_usb_busy()
		    && (hdr_have || len < NG_USB_HDR_LEN)) {
			while (hdr_have < NG_USB_HDR_LEN && len) {
				hdr[hdr_have++] = *buf++;
				len--;
			}
			if (hdr_have < NG_USB_HDR_LEN)
				return;
			hdr_have = 0;
			ng_usb_feed(hdr, NG_USB_HDR_LEN);
			continue;
		}
		uint16_t n = ng_usb_feed(buf, len);
		buf += n;
		len -= n;
	}
}

int ng_cdc_rx(uint8_t *buf, uint16_t len)
{
	void (*prev)(uint8_t *, uint8_t) = ng_reply;
	ng_reply = cdc_reply;
	ng_from_usb = 1;
	ng_cdc_feed(buf, len);
	ng_from_usb = 0;
	ng_reply = prev;
	return 0;
}

/* From the f057 write handler (TMOS context) */
uint8_t ng_parse_ble(uint8_t *val, uint16_t len)
{
	ng_reply = ng_notify_reply;
	uint8_t ret = ng_parse(val, len);
	ng_reply = hiddev_reply;
	return ret;
}

uint8_t ng_parse(uint8_t *val, uint16_t len)
{
	if (len < 1) return bleInvalidRange;
	uint8_t cmd = val[0];
	PRINT("LUT_LEN: %02x \n", CMD_LUT_LEN);
	if (cmd >= CMD_LUT_LEN) {
		PRINT("invalid command!\n");
		return bleInvalidRange;
	}

	if (cmd_lut[cmd]) {
		PRINT("executing [cmd %02x] \n", cmd);
		uint8_t ret = (*cmd_lut[cmd])(val + 1, len - 1);
		ng_notify(&ret, 1); // response to the client app
	} else {
		PRINT("function is not defined!\n");
	}
	return SUCCESS;
}