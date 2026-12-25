/**
 * TODO: needs constraints checking as some of the config fields may have
 * invalid values which will make the badge broke.
 */
#include "config.h"
#include "leddrv.h"
#include "resource.h"
#include "startup.h"
#include "res/foss-asia-2.xbm"
#include "debug.h"
#include "util/crc.h"

#include "ISP583.h"
#include <stdlib.h>
#include <stddef.h>

#define CFG_SIZE sizeof(badge_cfg_t)
/* Upstream put the config at the very end (0x7ED7..0x7FFE). That overlapped
 * the game highscore at 0x7FF8, whose page erase wiped the config tail, and
 * the config itself was written without an erase, so every save ANDed the new
 * bits into the old ones until everything read back as 0 - which the plain
 * CRC (init 0) accepted as valid: name "", always-on off, brightness 0.
 * Now: own page-aligned area, erase before write, CRC seeded so all-zero and
 * all-0xFF data never validate. */
#define CFG_DEF_FLASH_OFFS (0x7C00)
#define CFG_AREA_SIZE      (((CFG_SIZE) + EEPROM_PAGE_SIZE - 1) / EEPROM_PAGE_SIZE * EEPROM_PAGE_SIZE)
#define CFG_CRC_SEED       (0xA5)

/* EEPROM_READ/WRITE need 4-byte aligned buffers; badge_cfg_t is packed. */
static uint32_t cfg_buf[(CFG_SIZE + 3) / 4];

static uint8_t cfg_crc(uint8_t *a, int len)
{
	uint8_t crc = CFG_CRC_SEED;
	for (int i = 0; i < len; i++)
		crc = crc8_ccitt_update(crc, a[i]);
	return crc;
}

badge_cfg_t badge_cfg;

/* In case of first time firmware upgrading */
void cfg_fallback()
{
	badge_cfg.ble_always_on = 1;
	memcpy(badge_cfg.ble_devname, "LED Badge Magic\0\0\0\0", 20);
	/* OEM app testing: */
	// memcpy(badge_cfg.ble_devname, "LSLED\0\0\0\0\0\0\0\0\0\0\0\0\0\0", 20);

	badge_cfg.led_brightness = 0;
	badge_cfg.grey_brighter = GREY_BETTER;
	badge_cfg.startup_seen = CFG_STARTUP_SEEN;

	badge_cfg.splash_speedT = STARTUP_ON; // ms, 0 = no startup animation

	int splash_size = ALIGN_1BYTE(splash.w) * splash.h;
	memcpy(badge_cfg.splash_bm_bits, splash.bits, splash_size);
	badge_cfg.splash_bm_w = splash.w;
	badge_cfg.splash_bm_h = splash.h;
	badge_cfg.splash_bm_fh = splash.fh;

	badge_cfg.reset_rx = FALSE;
	badge_cfg.ble_security = 0;  // insecure by default
	badge_cfg.charging_screen_s = CHARGING_SCREEN_DEFAULT;
	badge_cfg.ble_passkey = BLE_PASSKEY_DEFAULT;
	cfg_ble_link_defaults(&badge_cfg.ble_link);
}

void cfg_ble_link_defaults(ble_link_t *l)
{
	l->conn_min = BLE_CONN_MIN_DEFAULT;
	l->conn_max = BLE_CONN_MAX_DEFAULT;
	l->conn_latency = BLE_CONN_LATENCY_DEFAULT;
	l->conn_timeout = BLE_CONN_TIMEOUT_DEFAULT;
	l->adv_min = BLE_ADV_MIN_DEFAULT;
	l->adv_max = BLE_ADV_MAX_DEFAULT;
	l->tx_dbm = BLE_TX_DBM_DEFAULT;
}

/* The highest power step at or below dbm (the lowest step if dbm is below
 * all of them). */
int8_t ble_tx_round(int dbm)
{
	static const int8_t lv[] = BLE_TX_LEVELS;
	int8_t r = lv[0];
	for (unsigned i = 0; i < sizeof(lv); i++)
		if (lv[i] <= dbm)
			r = lv[i];
	return r;
}

/* The limits from the Bluetooth Core spec (Vol 6, Part B, 4.5.1 and 4.5.2).
 * A client may refuse values that are allowed here, but nothing outside
 * them can get on the air. Returns 0 if the link settings are usable. */
int ble_link_check(const ble_link_t *c)
{
	if (c->conn_min < 6 || c->conn_max > 3200
	    || c->conn_min > c->conn_max)
		return -1;
	if (c->conn_latency > 499)
		return -2;
	if (c->conn_timeout < 10 || c->conn_timeout > 3200)
		return -3;
	/* timeout > (1 + latency) * max interval * 2, in 10 ms vs 1.25 ms units */
	if ((uint32_t)c->conn_timeout * 4
	    <= (1 + (uint32_t)c->conn_latency) * c->conn_max)
		return -4;
	if (c->adv_min < 32 || c->adv_max > 16384
	    || c->adv_min > c->adv_max)
		return -5;
	if (c->tx_dbm != ble_tx_round(c->tx_dbm))
		return -6;
	return 0;
}

void cfg_update_crc(badge_cfg_t *cfg)
{
	cfg->crc = cfg_crc((uint8_t *)cfg, CFG_SIZE - 1);
	PRINT(__func__);
	PRINT(": crc: %02X\n", cfg->crc);
}

int cfg_writeflash(uint16_t flash_offs, badge_cfg_t *cfg)
{
	if (flash_offs + CFG_SIZE > EEPROM_MAX_SIZE) {
		return -1;
	}
	cfg_update_crc(cfg);
	memcpy(cfg_buf, cfg, CFG_SIZE);
	leds_pause();
	int r = EEPROM_ERASE(flash_offs, CFG_AREA_SIZE);
	if (!r)
		r = EEPROM_WRITE(flash_offs, cfg_buf, CFG_SIZE);
	leds_resume();
	return r;
}

int cfg_readflash(uint16_t flash_offs, badge_cfg_t *cfg)
{
	int ret = EEPROM_READ(flash_offs, cfg_buf, CFG_SIZE);
	if (ret)
		return ret;
	memcpy(cfg, cfg_buf, CFG_SIZE);

	return cfg_crc((uint8_t *)cfg, CFG_SIZE);
}

int cfg_readflash_def(badge_cfg_t *cfg)
{
	return cfg_readflash(CFG_DEF_FLASH_OFFS, cfg);
}

int cfg_writeflash_def(badge_cfg_t *cfg)
{
	return cfg_writeflash(CFG_DEF_FLASH_OFFS, cfg);
}

/* Older configs are shorter: fields only ever get appended before the CRC,
 * so an old config is a prefix of the new one with its CRC where the first
 * new field is now. Take them over instead of falling back to defaults,
 * which would lose the name and every setting. */
#define CFG_OLD_SIZE(first_missing) (offsetof(badge_cfg_t, first_missing) + 1)
static const uint16_t cfg_old_sizes[] = {
	CFG_OLD_SIZE(ble_link),           /* 1.4.0 - 1.6.x */
	CFG_OLD_SIZE(ble_passkey),        /* 1.3.0 */
	CFG_OLD_SIZE(charging_screen_s),  /* before 1.3.0 */
};

static int cfg_read_old(badge_cfg_t *cfg, int size)
{
	int ret = EEPROM_READ(CFG_DEF_FLASH_OFFS, cfg_buf, size);
	if (ret)
		return ret;
	if (cfg_crc((uint8_t *)cfg_buf, size))
		return -1;
	int have = size - 1;	/* without its CRC */
	memcpy(cfg, cfg_buf, have);
	if (have <= offsetof(badge_cfg_t, charging_screen_s))
		cfg->charging_screen_s = CHARGING_SCREEN_DEFAULT;
	if (have <= offsetof(badge_cfg_t, ble_passkey))
		cfg->ble_passkey = BLE_PASSKEY_DEFAULT;
	if (have <= offsetof(badge_cfg_t, ble_link))
		cfg_ble_link_defaults(&cfg->ble_link);
	return 0;
}

void cfg_init()
{
	badge_cfg_t cfg;
	int r = cfg_readflash_def(&cfg);
	for (unsigned i = 0; r && i < sizeof(cfg_old_sizes) / sizeof(cfg_old_sizes[0]); i++)
		if (cfg_read_old(&cfg, cfg_old_sizes[i]) == 0)
			r = 0;
	if (cfg.ble_passkey > BLE_PASSKEY_MAX)
		cfg.ble_passkey = BLE_PASSKEY_DEFAULT;
	if (ble_link_check(&cfg.ble_link))
		cfg_ble_link_defaults(&cfg.ble_link);
	if (r) {
		cfg_fallback();
		PRINT("configuration falling back: %02x\n", r);
	} else {
		/* The startup animation is on from v68 on: settings from before
		 * get it too, once. It's saved with the next setting that is,
		 * so switched off it stays off. */
		if (cfg.startup_seen != CFG_STARTUP_SEEN) {
			cfg.startup_seen = CFG_STARTUP_SEEN;
			if (!cfg.splash_speedT)
				cfg.splash_speedT = STARTUP_ON;
		}
		memcpy(&badge_cfg, &cfg, CFG_SIZE);
		PRINT("configuration read from flash successfully\n");
	}
}
