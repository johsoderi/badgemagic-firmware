#ifndef __BOOTLOADER_H__
#define __BOOTLOADER_H__

#include <stdint.h>

/* The board this is built for, in the status reply; the file says it as well
 * (fw_board), so that nobody flashes the other board's. */
#if HW_KEY_COUNT == 2 && defined(LED_T_PB6)
#define FW_BOARD      1
#define FW_BOARD_NAME "usb-c"
#elif HW_KEY_COUNT == 2 && !defined(HARDWARE_REV1) && !defined(HARDWARE_REV3)
#define FW_BOARD      2
#define FW_BOARD_NAME "micro-usb"
#else
#define FW_BOARD      0
#define FW_BOARD_NAME "other"
#endif

#define BOOTLOADER_NOTE 0xB5	/* in startup_CH583.S too */

void bootloader_request(void);

#endif /* __BOOTLOADER_H__ */
