#ifndef __USERCLIP_H__
#define __USERCLIP_H__

#include <stdint.h>

/* One clip uploaded over USB (badgetool clip / sprite), kept in the last
 * 64 KB of the code flash, apart from the firmware (which the linker script
 * keeps below it), and shown in DEMOS after the built-in clips. */
#define UCLIP_ADDR	0x60000
#define UCLIP_SIZE	0x10000
#define UCLIP_HDR	32
#define UCLIP_MAX	(UCLIP_SIZE - UCLIP_HDR)

struct uclip_hdr {
	uint32_t magic;		/* 'UCLP' */
	uint32_t len;		/* bytes of clip data after the header */
	uint32_t crc;		/* CRC-32 of the data */
	uint16_t frames, ms;	/* same as struct video_clip */
	char name[12];		/* menu name, 0-terminated */
	uint16_t extra;		/* the last this many bytes of len: the clock, see demos.c */
	uint16_t pad;
};

int uclip_valid(void);
const struct uclip_hdr *uclip_header(void);	/* NULL when there is none */
const uint8_t *uclip_data(void);
/* the clock that goes with it (NULL if none), and its size */
const uint8_t *uclip_extra(int *len);

/* ng misc 13, see userclip.c */
uint8_t uclip_cmd(uint8_t *val, uint16_t len);

#endif /* __USERCLIP_H__ */
