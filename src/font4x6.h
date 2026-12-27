#ifndef FONT4X6_H
#define FONT4X6_H

#include <stdint.h>

/* The characters the charging screen and the pet's clock need in the 4x6 font
 * (X11 misc-fixed, FONT_4X6 in badgetool.py): width, then columns, bit y =
 * row y. None goes below the line: 5 rows. */
#define FONT4X6_N	16
extern const struct font4x6 { char c; uint8_t w, col[3]; } font4x6[FONT4X6_N];

#endif
