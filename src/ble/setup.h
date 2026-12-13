#ifndef __BLE_SETUP_H__
#define __BLE_SETUP_H__

#include <stdint.h>

void tmos_clockInit(void);
void ble_hardwareInit(void);
void peripheral_init(void);

void ble_enable_advertise();
void ble_disable_advertise();

/* Pairing PIN (see badge_cfg.ble_security / ble_passkey) */
extern const uint8_t ble_sc_ok;
void ble_apply_security();
void ble_security_changed();
int ble_link_allowed(uint16_t connHandle);
void ble_security_bypass();
void ble_security_bypass_end();
void ble_forget_bonds();
uint8_t ble_bond_count();

/* Link settings (badge_cfg.ble_conn_*, ble_adv_*, ble_tx_dbm) */
uint8_t ble_tx_code();
void ble_link_changed();
int ble_link_info(uint16_t *interval, uint16_t *latency, uint16_t *timeout);

/* in main.c: redraws BT-PAIRING after the PIN or security changed */
void bt_pairing_refresh();

#endif /* __BLE_SETUP_H__ */
