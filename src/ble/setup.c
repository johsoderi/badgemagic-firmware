#include "../rtc.h"
#include <memory.h>
#include <stdlib.h>

#include "setup.h"
#include "../leddrv.h"
#include "CH58xBLE_LIB.h"
#include "CH58x_common.h"

#ifndef BLE_BUFF_LEN
// MTU = 96 but clients should request new MTU, otherwise default will be 23.
// 96 so a whole ng stream frame (1 + 88 bytes) fits in one write instead of
// a 3-round-trip long write. Do not raise this without also growing
// BLE_MEMHEAP_SIZE: buffer memory is BLE_BUFF_NUM * BLE_BUFF_LEN (22 * 100
// here), and 128 with the old 6 KiB heap starved it and stopped connections
// from establishing.
#define BLE_BUFF_LEN (96 + 4)
#endif

#ifndef BLE_TX_NUM_EVENT
#define BLE_TX_NUM_EVENT                    1
#endif

#ifndef BLE_MEMHEAP_SIZE
#define BLE_MEMHEAP_SIZE                    (1024 * 7)
#endif

#ifndef CENTRAL_MAX_CONNECTION
#define CENTRAL_MAX_CONNECTION              1
#endif

#ifndef BLE_BUFF_NUM
// The BLE lib automatically stack up Write Long messages in Write handler.
// A connection will be disconnected if this number is some how not enough.
#define BLE_BUFF_NUM        (512 / 23)
#endif

#ifndef PERIPHERAL_MAX_CONNECTION
#define PERIPHERAL_MAX_CONNECTION           1
#endif

/* Bonds (pairing keys) live right below the config (0x7C00..0x7DFF); the
 * slots grow from 0 and are far smaller, they have to fit in RAM first.
 * One block per bonded device, two devices (say a PC and a phone): with a
 * single block, pairing the phone pushed out the PC. A third device makes
 * the stack erase all bonds. Upstream left SNVAddr at 0, nothing was kept. */
#define BLE_SNV_NUM                         2
#define BLE_SNV_BLOCK                       (EEPROM_PAGE_SIZE)
#define BLE_SNV_ADDR                        (0x7C00 - BLE_SNV_BLOCK * BLE_SNV_NUM)

/* LE Secure Connections needs BufMaxLen > 69 (see bleConfig_t). Every build
 * has the 100-byte buffer since 1.7.0; before that, the builds without
 * fast BLE had 68 bytes and fell back to legacy passkey pairing. */
const uint8_t ble_sc_ok = BLE_BUFF_LEN > 69;

static __attribute__((aligned(4), section(".noinit")))
uint32_t MEM_BUF[BLE_MEMHEAP_SIZE / 4];

static uint32_t snv_read(uint32_t addr, uint32_t num, uint32_t *buf)
{
	EEPROM_READ(addr, buf, num * 4);
	return 0;
}

/* WCH's sample erases two pages from addr whatever it writes, which could
 * reach the config, so erase just the pages being written (other bonds
 * sit in the other blocks). */
static uint32_t snv_write(uint32_t addr, uint32_t num, uint32_t *buf)
{
	if (addr < BLE_SNV_ADDR || addr + num * 4 > BLE_SNV_ADDR + BLE_SNV_BLOCK * BLE_SNV_NUM)
		return 1;
	uint32_t start = addr / EEPROM_PAGE_SIZE * EEPROM_PAGE_SIZE;
	uint32_t end = (addr + num * 4 + EEPROM_PAGE_SIZE - 1) / EEPROM_PAGE_SIZE * EEPROM_PAGE_SIZE;
	leds_pause();
	uint32_t r = EEPROM_ERASE(start, end - start);
	if (!r)
		r = EEPROM_WRITE(addr, buf, num * 4);
	leds_resume();
	return r;
}

static void lsi_calib(void)
{
	Calibration_LSI(Level_128);
}

void tmos_clockInit(void)
{
	sys_safe_access_enable();
	R8_CK32K_CONFIG &= ~(RB_CLK_OSC32K_XT | RB_CLK_XT32K_PON);
	sys_safe_access_enable();
	R8_CK32K_CONFIG |= RB_CLK_INT32K_PON;
	sys_safe_access_disable();
	rtc_calibrate_lsi();	/* interrupts off: they spoil the measurement */

	/* The RTC sits in the always-on domain and survives resets and shutdown
	 * as long as the battery holds, so only reset it when it is unset (after
	 * power-on it counts up from 2020-01-01). Re-initialising it on every
	 * boot threw the clock back to 00:00 each restart. */
	uint16_t y, mo, d, h, mi, s;
	RTC_GetTime(&y, &mo, &d, &h, &mi, &s);
	if (y < 2025)
		rtc_set(2020, 1, 1, 0, 0, 0);
	TMOS_TimerInit(0);
}

void ble_hardwareInit(void)
{
	bleConfig_t cfg;
	memset(&cfg, 0, sizeof(bleConfig_t));

	cfg.MEMAddr = (uint32_t)MEM_BUF;
	cfg.MEMLen = (uint32_t)BLE_MEMHEAP_SIZE;
	cfg.BufMaxLen = (uint32_t)BLE_BUFF_LEN;
	cfg.BufNumber = (uint32_t)BLE_BUFF_NUM;
	cfg.TxNumEvent = (uint32_t)BLE_TX_NUM_EVENT;
	cfg.TxPower = (uint32_t)ble_tx_code();	/* badge_cfg.ble_link.tx_dbm */
	cfg.ConnectNumber = (PERIPHERAL_MAX_CONNECTION & 3) | (CENTRAL_MAX_CONNECTION << 2);

	cfg.SelRTCClock = (1 << 7) | 0x02;

	cfg.rcCB = lsi_calib;

	cfg.SNVAddr = BLE_SNV_ADDR;
	cfg.SNVBlock = BLE_SNV_BLOCK;
	cfg.SNVNum = BLE_SNV_NUM;
	cfg.readFlashCB = snv_read;
	cfg.writeFlashCB = snv_write;

	uint8_t m[6];
	GetMACAddress(m);
	memcpy(cfg.MacAddr, m, 6);

	BLE_LibInit(&cfg);
}
