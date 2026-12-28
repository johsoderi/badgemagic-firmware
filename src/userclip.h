#ifndef __USERCLIP_H__
#define __USERCLIP_H__

#include <stdint.h>

/* The clip library: clips uploaded over USB or Bluetooth (badgetool, the web
 * app), in the last 192 KB of the code flash, apart from the firmware (which
 * the linker script keeps below it). Each clip is one run of 4 KB blocks with
 * its header first; there is no index, the headers are found by looking at
 * the blocks. They show up in My Clips or My Clocks. */
#ifndef UCLIP_ADDR	/* the host tests put it elsewhere */
#define UCLIP_ADDR	0x40000
#endif
#define UCLIP_BLOCK	4096
#define UCLIP_BLOCKS	48
#define UCLIP_MAX	(UCLIP_BLOCKS * UCLIP_BLOCK - sizeof(struct uclip_hdr))

enum { CLIP_KIND_CLIP, CLIP_KIND_CLOCK };

struct uclip_hdr {		/* the data comes right after it */
	uint32_t magic;		/* 'UCL2' */
	uint32_t len;		/* bytes of data: frames, clock, source */
	uint32_t crc;		/* CRC-32 of the data */
	uint16_t frames, ms;	/* how many, and how long each shows */
	char name[12];		/* menu name, 0-terminated */
	uint16_t extra;		/* bytes of clock and sync after the frames, see demos.c */
	uint16_t src;		/* bytes at the very end: what the apps made it from
				 * (sprites and settings); the badge doesn't look inside */
	uint8_t id;		/* 1-255, stays with the clip; the built-in clock has 0 */
	uint8_t kind;		/* bits 0-3: CLIP_KIND_*, bits 4-5: quarter turns
				 * clockwise from upright onto the badge (for the
				 * apps: odd is portrait), see uclip_kind() */
	uint16_t check;		/* over the header, see hdr_check() */
};
_Static_assert(sizeof(struct uclip_hdr) == 36, "the tools know this layout");

static inline int uclip_kind(const struct uclip_hdr *h)
{
	return h->kind & 15;
}

/* the bytes of data that are frames */
static inline uint32_t uclip_frames_len(const struct uclip_hdr *h)
{
	return h->len - h->extra - h->src;
}

void uclip_init(void);
/* kind: CLIP_KIND_*; the clocks start with the built-in one, unless it was removed */
int uclips_count(int kind);
const struct uclip_hdr *uclip_nth(int kind, int i);	/* in menu order, NULL past the end */
/* id 0: the built-in clock. NULL: there is no such clip, or not any more */
const struct uclip_hdr *uclip_by_id(int id);
int uclip_busy(void);				/* an upload or a tidy-up is going on */
/* changes whenever a clip came, went or moved: look it up again */
extern volatile uint8_t uclip_gen;

/* ng misc 13, see userclip.c */
uint8_t uclip_cmd(uint8_t *val, uint16_t len);

#endif /* __USERCLIP_H__ */
