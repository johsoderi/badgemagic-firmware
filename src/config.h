#ifndef __CONFIG_H__
#define __CONFIG_H__

#include <stdint.h>

#include "xbm.h"
#include "leddrv.h"

#define SPLASH_MIN_SPEED_T (0) // ms

#define SPLASH_MAX_WIDTH (48) // pixels
#define SPLASH_MAX_HEIGHT (44) // pixels
#define SPLASH_MAX_SIZE (ALIGN_1BYTE(SPLASH_MAX_WIDTH) * SPLASH_MAX_HEIGHT)

#define BLE_PASSKEY_DEFAULT (123456)
#define BLE_PASSKEY_MAX     (999999)

/* Bluetooth link settings, in Bluetooth units, checked by ble_link_check() */
typedef struct {
	uint16_t conn_min;     // connection interval, 1.25 ms units
	uint16_t conn_max;
	uint16_t conn_latency; // connection events the badge may skip
	uint16_t conn_timeout; // supervision timeout, 10 ms units
	uint16_t adv_min;      // advertising interval, 0.625 ms units
	uint16_t adv_max;
	int8_t tx_dbm;         // radio power, one of BLE_TX_LEVELS
} __attribute__((packed)) ble_link_t;

typedef struct {
	// Turn on Bluetooth while in Normal mode and disable Downloads mode
	uint8_t ble_always_on;
	char ble_devname[20];

	uint8_t led_brightness;
	/* These two bytes were a scan frequency nothing used, saved as 2000: so
	 * only 1 counts, and older settings stay valid. */
	uint8_t grey_brighter; // 1 = GREY_BRIGHTER, anything else = GREY_BETTER;
	                       // from v100 on 2 and 3 are those with CFG_PLUG_OFF
	/* CFG_STARTUP_SEEN = splash_speedT was set with v68 or later. Before that
	 * off was the default, and this byte 0 or 7. */
	uint8_t startup_seen;

	uint8_t splash_bm_bits[SPLASH_MAX_SIZE]; // Up to 48x44 (Width x Height)
	uint8_t splash_bm_w;
	uint8_t splash_bm_h;
	uint8_t splash_bm_fh;

	// Speed in period of micro second. The lower value, the higher speed
	uint16_t splash_speedT;
	uint8_t reset_rx; // Reset after bitmap received
	uint8_t ble_security;  // 1 = BLE clients must pair with ble_passkey, 0 = open
	uint8_t charging_screen_s; // boot charging screen in seconds, 0 = skip it
	uint32_t ble_passkey;  // 6-digit BLE pairing PIN, 0..999999

	ble_link_t ble_link;   // 1.7.0, set with misc command 10

	uint8_t crc;
} __attribute__((packed)) badge_cfg_t;

#define CFG_PLUG_OFF             (2)
#define cfg_brighter()    ((badge_cfg.grey_brighter & ~CFG_PLUG_OFF) == GREY_BRIGHTER)
/* the animation when power is plugged in, see plug.c */
#define cfg_plug_shown()  (badge_cfg.grey_brighter < 2 || badge_cfg.grey_brighter > 3)
#define CFG_STARTUP_SEEN         (0x68)
#define CHARGING_SCREEN_DEFAULT  (2)    // seconds

/* 15-30 ms, no latency, 4 s timeout: what the fastble builds used */
#define BLE_CONN_MIN_DEFAULT     (12)
#define BLE_CONN_MAX_DEFAULT     (24)
#define BLE_CONN_LATENCY_DEFAULT (0)
#define BLE_CONN_TIMEOUT_DEFAULT (400)
#define BLE_ADV_MIN_DEFAULT      (100)  // 62.5 ms
#define BLE_ADV_MAX_DEFAULT      (200)  // 125 ms
#define BLE_TX_DBM_DEFAULT       (6)

/* The radio's power steps in dBm, see LL_TX_POWEER_* */
#define BLE_TX_LEVELS { -16, -12, -8, -5, -3, -1, 0, 1, 2, 3, 4, 5, 6 }

extern badge_cfg_t badge_cfg;

void cfg_ble_link_defaults(ble_link_t *l);
int ble_link_check(const ble_link_t *l);
int8_t ble_tx_round(int dbm);

void cfg_init();
int cfg_writeflash(uint16_t flash_offs, badge_cfg_t *cfg);
int cfg_readflash(uint16_t flash_offs, badge_cfg_t *cfg);
int cfg_writeflash_def(badge_cfg_t *cfg);
int cfg_readflash_def(badge_cfg_t *cfg);
void cfg_fallback();

#endif /* __CONFIG_H__ */
