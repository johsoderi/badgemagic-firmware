#ifndef __NG_CTRL_H__
#define __NG_CTRL_H__

#include <stdint.h>

// enum NG_STATUS {
	
// };

uint8_t next_packet(uint8_t *val, uint16_t len);
uint8_t power_setting(uint8_t *val, uint16_t len);
uint8_t ble_setting(uint8_t *val, uint16_t len);
uint8_t streaming_setting(uint8_t *val, uint16_t len);
uint8_t stream_bitmap(uint8_t *val, uint16_t len);
uint8_t stream_grey(uint8_t *val, uint16_t len);
uint8_t flash_splash_screen(uint8_t *val, uint16_t len);

extern const uint8_t (*cmd_lut[])(uint8_t *val, uint16_t len);
uint8_t ng_parse(uint8_t *val, uint16_t len);
uint8_t ng_parse_ble(uint8_t *val, uint16_t len);
uint8_t show_slot_request(uint8_t slot);	/* main.c */
uint8_t slots_filled(void);			/* main.c */
int ng_usb_rx(uint8_t *buf, uint16_t len);
int ng_cdc_rx(uint8_t *buf, uint16_t len);

void ng_send_reply(uint8_t *buf, uint8_t len);

#endif /* __NG_CTRL_H__ */
