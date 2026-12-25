/* Sends a clip to the badge at the other end of the USB cable.
 *
 * This badge becomes the USB host and does what the web app does: the ng
 * commands of userclip.c, one 64-byte HID report each, so the other one needs
 * nothing new. One command is one packet, and all of them can be repeated, so
 * a lost or doubled packet does no harm; the CRC at the end decides.
 *
 * Every turn (usbsend_poll()) takes a few packets and lets Bluetooth and the
 * buttons in between. The turns come from main.c's task: TMOS has no room for
 * one more of our own.
 */
#include <string.h>
#include "CH58x_common.h"
#include "CH58xBLE_LIB.h"
#include "usb/host.h"
#include "userclip.h"
#include "usbsend.h"

#define MS(x)		((x) * 8 / 5)	/* TMOS ticks of 625 us */
#define CHUNK		52	/* bytes of a clip in a report */
#define EP		1	/* the HID one, both ways */
#define ADDRESS		5

#define FIND_T		MS(30000)
#define STEADY_T	MS(100)
#define RESET_T		MS(15)
#define SILENT_T	MS(700)		/* no answer to anything: unplugged */
#define DATA_T		MS(300)		/* at most a block to erase */
#define REPLY_T		MS(2000)	/* it may be erasing flash, or adding up 190 KB */

enum { S_OFF, S_FIND, S_STEADY, S_RESET, S_SETTLE, S_STATUS, S_SPACE, S_BEGIN, S_TIDY, S_TIDYING, S_DATA, S_END };

static uint8_t state, gen, percent, restarts;
static const struct uclip_hdr *clip;
static uint32_t since, heard, asked, off;

/* the command going on */
static uint8_t waiting, tries, out_tog, in_tog, in_synced;

static uint32_t now(void)
{
	return TMOS_GetSystemClock();
}

static void enter(int s)
{
	state = s;
	since = now();
	waiting = tries = 0;
}

static void finish(const char *top, const char *bottom)
{
	usbsend_stop();
	usbsend_show(top, bottom);
}

static void put32(uint8_t *p, uint32_t v)
{
	for (int i = 0; i < 4; i++)
		p[i] = v >> (8 * i);
}

/* the command of this state, as a report */
static void command(void)
{
	uint8_t *t = usbh_tx, *v = t + 7;
	int n = 0;

	memset(t, 0, 64);
	t[0] = 'N';
	t[1] = 'G';
	t[4] = 8;		/* misc */
	t[5] = 13;		/* the clip library */
	switch (state) {
	case S_STATUS:
		t[5] = 4;
		n = -1;
		break;
	case S_SPACE:
	case S_TIDYING:
		t[6] = 5;
		break;
	case S_BEGIN:
		t[6] = 0;
		put32(v, clip->len);
		v[4] = clip->frames;
		v[5] = clip->frames >> 8;
		v[6] = clip->ms;
		v[7] = clip->ms >> 8;
		memcpy(v + 8, clip->name, 12);
		v[20] = clip->extra;
		v[21] = clip->extra >> 8;
		v[22] = clip->src;
		v[23] = clip->src >> 8;
		v[24] = clip->kind;
		n = 25;
		break;
	case S_TIDY:
		t[6] = 6;
		break;
	case S_DATA:
		t[6] = 1;
		put32(v, off);
		n = clip->len - off < CHUNK ? clip->len - off : CHUNK;
		memcpy(v + 4, (const uint8_t *)(clip + 1) + off, n);
		n = 4 + ((n + 3) & ~3);
		break;
	case S_END:
		t[6] = 2;
		put32(v, clip->crc);
		n = 4;
		break;
	}
	t[2] = 3 + n;
}

/* is the report in usbh_rx the answer to it? */
static int is_reply(void)
{
	if (state == S_STATUS)
		return !memcmp(usbh_rx, "STA", 3);
	return !memcmp(usbh_rx, "UCL", 3) && usbh_rx[3] == usbh_tx[6];
}

/* One packet of the command. 1 = answered, 0 = go on, -1 = not yet, wait a
 * little, -2 = gave up */
static int step(void)
{
	int r, tog = 0;
	uint8_t len = 0;
	uint32_t most = state == S_STATUS ? MS(500) : state == S_DATA ? DATA_T : REPLY_T;

	if (!waiting) {
		command();
		r = usbh_out(EP, out_tog, 64);
		if (r == USBH_OK) {
			out_tog ^= 1;
			waiting = 1;
			asked = now();
		}
	} else {
		r = usbh_in(EP, in_tog, &len, &tog);
		if (r == USBH_OK) {
			/* DATA0 or 1 to begin with depends on what it did before;
			 * then the same one twice is a packet it sent again */
			int again = in_synced && tog != in_tog;
			in_synced = 1;
			in_tog = !tog;
			heard = now();
			if (!again && len == 64 && is_reply()) {
				waiting = tries = 0;
				return 1;
			}
		} else if (now() - asked > most) {
			waiting = 0;
			if (++tries >= 4)
				return -2;
		}
	}
	if (r != USBH_NONE)
		heard = now();
	return r == USBH_OK ? 0 : -1;
}

/* What the answer means for the next step */
static void answered(void)
{
	int8_t st = usbh_rx[4];
	const uint8_t *d = usbh_rx + 5;

	if (state == S_STATUS) {
		if (usbh_rx[43] & 2) {	/* still on its charging screen: that skips it */
			usbsend_show("Press its", "button");
			enter(S_SETTLE);
		} else
			enter(S_SPACE);
		return;
	}
	if (st == -8) {			/* it's tidying up, or starting */
		if (state != S_TIDYING)
			enter(state == S_SPACE ? S_SETTLE : S_TIDYING);
		return;
	}
	switch (state) {
	case S_SPACE:
		/* 2: quarter turns, 4: clocks with scripts */
		if (st || d[0] < (uclip_kind(clip) == CLIP_KIND_CLOCK ? 4 : 2))
			finish("Too old", "firmware");
		else
			enter(S_BEGIN);
		break;
	case S_BEGIN:
		if (st == -7) {		/* there is room, but not in one piece */
			enter(restarts++ < 3 ? S_TIDY : S_TIDYING);
			break;
		}
		if (st) {
			finish(st == -6 ? "No room" : "It said", st == -6 ? "over there" : "no");
			break;
		}
		off = 0;
		percent = 255;
		enter(S_DATA);
		break;
	case S_TIDY:
		enter(S_TIDYING);
		break;
	case S_TIDYING:
		if (!st && !d[6])
			enter(S_BEGIN);
		else if (now() - since > MS(60000))
			finish("Failed", "Try again");
		break;
	case S_DATA:
		if (!st) {
			off += CHUNK;
			if (off >= clip->len)
				enter(S_END);
			break;
		}
		/* fall through */
	case S_END:
		if (!st) {
			finish("Sent!", clip->name);
		} else if (restarts++ < 3) {	/* also when only its last answer got lost */
			enter(S_BEGIN);
		} else {
			finish("Failed", "Try again");
		}
		break;
	}
}

static void show_progress(void)
{
	int p = off * 100 / clip->len;
	if (p > 99)
		p = 99;
	if (p == percent)
		return;
	percent = p;
	char s[4] = { p / 10 + '0', p % 10 + '0', '%', 0 };
	usbsend_show("Sending", p < 10 ? s + 1 : s);
}

static int hello(void)
{
	uint8_t n = 0;
	/* Its address first: until it gets a new one it may use its old one */
	if (usbh_ctrl(0x00, USB_SET_ADDRESS, ADDRESS, 0, NULL) != USBH_OK)
		return 0;
	usbh_address(ADDRESS);
	mDelaymS(3);
	if (usbh_ctrl(0x80, USB_GET_DESCRIPTOR, 0x0100, 18, &n) != USBH_OK || n != 18)
		return 0;
	if (usbh_rx[8] != 0x16 || usbh_rx[9] != 0x04 || usbh_rx[10] != 0x20 || usbh_rx[11] != 0x50)
		return -1;
	return usbh_ctrl(0x00, USB_SET_CONFIGURATION, 1, 0, NULL) == USBH_OK;
}

/* One turn; returns the ticks until the next, 0 = at once */
static int turn(void)
{
	static uint8_t greeted;
	uint32_t t = now() - since;

	if (gen != uclip_gen) {		/* the library changed, over Bluetooth */
		finish("Failed", "Try again");
		return 0;
	}
	if (state > S_STEADY && state != S_RESET && !usbh_attached()) {
		if (now() - heard > MS(200)) {
			finish("Cable", "unplugged");
			return 0;
		}
		return 1;
	}
	switch (state) {
	case S_FIND:
		if (usbh_attached())
			enter(S_STEADY);
		else if (t > FIND_T)
			finish("No badge", "found");
		return MS(10);
	case S_STEADY:
		if (!usbh_attached()) {
			state = S_FIND;	/* since: about the time it began */
		} else if (t > STEADY_T) {
			usbh_reset(1);
			greeted = 0;
			enter(S_RESET);
		}
		return MS(10);
	case S_RESET:
		if (t < RESET_T)
			return 1;
		usbh_reset(0);
		heard = now();
		enter(S_SETTLE);
		return 1;
	case S_SETTLE:			/* here too while it is still starting up */
		usbh_enable();
		heard = now();
		if (t < (greeted ? MS(300) : MS(50)))
			return 1;
		if (!greeted) {
			int r = hello();
			if (r < 0) {
				finish("Not a", "badge");
				return 0;
			}
			if (!r) {
				if (restarts++ < 3) {
					enter(S_STEADY);
					return 1;
				}
				finish("No answer", "");
				return 0;
			}
			greeted = 1;
			restarts = 0;
			out_tog = in_tog = in_synced = 0;
			usbsend_show("Connected", "");
			heard = now();
		}
		enter(S_STATUS);
		return 0;
	}
	usbh_enable();
	for (int i = 0; i < 12; i++) {
		int s = state, r = step();
		if (r == 1) {
			answered();
			if (state == S_DATA)
				show_progress();
			if (state != s || s == S_TIDYING)
				return state == S_TIDYING ? MS(100) : 0;
		} else if (r == -2) {
			finish("No answer", "");
			return 0;
		} else if (r == -1) {
			if (now() - heard > SILENT_T) {
				finish("Cable", "unplugged");
				return 0;
			}
			if (i > 5)
				return 1;
			mDelayuS(30);
		}
	}
	return 0;
}

int usbsend_poll(void)
{
	if (state != S_OFF && !usbsend_wanted())
		usbsend_stop();
	if (state == S_OFF)
		return -1;
	int wait = turn();
	return state == S_OFF ? -1 : wait;
}

int usbsend_start(int id)
{
	usbsend_stop();
	clip = id ? uclip_by_id(id) : NULL;
	if (!clip)
		return -1;
	gen = uclip_gen;
	restarts = 0;
	usbh_start();
	enter(S_FIND);
	usbsend_show("Connect", "cable");
	return 0;
}

void usbsend_stop(void)
{
	if (state == S_OFF)
		return;
	state = S_OFF;
	usbh_stop();
}
