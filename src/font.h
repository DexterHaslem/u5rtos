#ifndef FONT8X16_H
#define FONT8X16_H

#include <stdint.h>

#define FONT_W 8
#define FONT_H 16
#define FONT_FIRST 0x20
#define FONT_GLYPHS 95

extern const uint8_t font8x16[FONT_GLYPHS][FONT_H];

#endif
