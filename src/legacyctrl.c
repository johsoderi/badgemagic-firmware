#include "rtc.h"
#include "data.h"
#include "power.h"
#include "leddrv.h"
#include "debug.h"
#include "legacyctrl.h"
#include "CH58x_common.h"
#include "usb/usb.h"

int legacy_ble_rx(uint8_t *val, uint16_t len)
{
	_TRACE();
	static uint16_t c, data_len, n;
	static uint8_t *data;

	if (len != LEGACY_TRANSFER_WIDTH) {
		char buf[32];
		int blen = snprintf(buf, sizeof(buf), "BLE: width mismatch %d\n", len);
		cdc_tx_poll((uint8_t *)buf, blen, 10);
		return -1;
	}

	/* The PIN is BLE pairing now (see ble_apply_security()), checked before
	 * we get here. Apps written for upstream's 4-digit code still send it
	 * ahead of the header: skip it instead of failing the upload. */
	if (!data && memcmp(val, "wang", 4)
	    && val[0] >= '0' && val[0] <= '9' && val[1] >= '0' && val[1] <= '9'
	    && val[2] >= '0' && val[2] <= '9' && val[3] >= '0' && val[3] <= '9')
		return 0;

	// log transfer progress over CDC
	{
		char buf[48];
		int blen = snprintf(buf, sizeof(buf), "BLE: rx packet c=%d len=%d\n", c, len);
		cdc_tx_poll((uint8_t *)buf, blen, 10);
	}

	if (c == 0) {
		if (memcmp(val, "wang", 5)) {
			char buf[32];
			int blen = snprintf(buf, sizeof(buf), "BLE: not a header\n");
			cdc_tx_poll((uint8_t *)buf, blen, 10);
			return -2;
		} else {
			free(data);
			data = malloc(sizeof(data_legacy_t));
			if (!data) {
				char buf[32];
				int blen = snprintf(buf, sizeof(buf), "BLE: malloc failed\n");
				cdc_tx_poll((uint8_t *)buf, blen, 10);
				return -3;
			}
		}
	} else {
		if (!memcmp(val, "wang", 5)) {
			free(data);
			c = 0;
			data = malloc(sizeof(data_legacy_t));
			if (!data) {
				char buf[32];
				int blen = snprintf(buf, sizeof(buf), "BLE: malloc failed\n");
				cdc_tx_poll((uint8_t *)buf, blen, 10);
				return -3;
			}
		}
	}

	memcpy(data + c * len, val, len);

	if (c == 1) {
		data_legacy_t *d = (data_legacy_t *)data;
		n = bigendian16_sum(d->sizes, 8);
		data_len = LEGACY_HEADER_SIZE + LED_ROWS * n;
		char buf[48];
		int blen = snprintf(buf, sizeof(buf), "BLE: data_len=%d\n", data_len);
		cdc_tx_poll((uint8_t *)buf, blen, 10);
		/* Writes are 16 bytes, so the last one runs up to 15 bytes past
		 * data_len (padding): size the buffer for whole writes. */
		data = realloc(data, (data_len + LEGACY_TRANSFER_WIDTH - 1)
		                     / LEGACY_TRANSFER_WIDTH * LEGACY_TRANSFER_WIDTH);
		if (!data) {
			char buf2[32];
			int blen2 = snprintf(buf2, sizeof(buf2), "BLE: realloc failed\n");
			cdc_tx_poll((uint8_t *)buf2, blen2, 10);
			return -3;
		}
	}

	if (c > 2 && ((c+1) * LEGACY_TRANSFER_WIDTH) >= data_len) {
		char buf[32];
		int blen = snprintf(buf, sizeof(buf), "BLE: transfer complete\n");
		cdc_tx_poll((uint8_t *)buf, blen, 10);
		data_legacy_t *d = (data_legacy_t *)data;
		rtc_set(2000 + ((d->timestamp[0] - 208 + 256) % 256), d->timestamp[1], d->timestamp[2], d->timestamp[3], d->timestamp[4], d->timestamp[5]);
		data_flatSave(data, data_len);
		free(data);
		data = NULL;
		handle_after_rx();
	}

	c++;
	return 0;
}

static uint16_t rx_len;

/* True while a legacy USB transfer is still being reassembled. */
int legacy_usb_busy()
{
	return rx_len != 0;
}

int legacy_usb_rx(uint8_t *buf, uint16_t len)
{
	static uint16_t data_len, cap;
	static uint8_t *data;

	PRINT("dump first 8 bytes: %02x %02x %02x %02x %02x %02x %02x %02x\n",
				buf[0], buf[1], buf[2], buf[3],
				buf[4], buf[5], buf[6], buf[7]);

	if (rx_len == 0) {
		if (memcmp(buf, "wang", 5))
			return -1;

		cap = (len > LEGACY_HEADER_SIZE ? len : sizeof(data_legacy_t))
		      + MAX_PACKET_SIZE;
		data = malloc(cap);
		if (!data)
			return -1;
	}

	/* HID reports are always 64 bytes, so the last one carries padding
	 * past the end of the transfer. Upstream copied it anyway and wrote up
	 * to 63 bytes past the buffer, which corrupted the heap and now and
	 * then crashed the badge after a USB upload. Drop what doesn't fit. */
	uint16_t n = len < cap - rx_len ? len : cap - rx_len;
	memcpy(data + rx_len, buf, n);
	rx_len += n;

	if (!data_len && rx_len >= LEGACY_HEADER_SIZE) {
		data_legacy_t *d = (data_legacy_t *)data;
		uint16_t cols = bigendian16_sum(d->sizes, 8);
		data_len = LEGACY_HEADER_SIZE + LED_ROWS * cols;
		if (data_len > cap) {
			uint8_t *bigger = realloc(data, data_len);
			if (!bigger) {
				free(data);
				data = NULL;
				rx_len = data_len = 0;
				return -1;
			}
			data = bigger;
			cap = data_len;
		}
	}

	if ((rx_len > LEGACY_HEADER_SIZE) && rx_len >= data_len) {
		data_flatSave(data, data_len);
		free(data);
		data = NULL;
		rx_len = 0;
		data_len = 0;
		handle_after_rx();
	}
	return 0;
}