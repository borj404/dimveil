// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 borj404

/**
 * @file glyphs.h
 * Character glyph tables for text art rendering
 *
 * Each character set provides 64 glyphs ordered by visual density (darkest to lightest)
 * 8x8 glyphs: 1 byte per row, MSB = leftmost pixel
 * 16x16 glyphs: 2 bytes per row, MSB = leftmost pixel
 */

#ifndef GLYPHS_H
#define GLYPHS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GLYPH_8     8
#define GLYPH_16    16
#define GLYPH_COUNT 64

typedef enum {
    GLYPH_SET_ASCII,
    GLYPH_SET_RUSSIAN,
    GLYPH_SET_KATAKANA,
    GLYPH_SET_THAI,
    GLYPH_SET_COUNT
} GlyphSet;

// ASCII (default)
extern const uint8_t ASCII_8X8[GLYPH_COUNT][GLYPH_8];
extern const uint16_t ASCII_16X16[GLYPH_COUNT][GLYPH_16];

// Russian
extern const uint8_t RUSSIAN_8X8[GLYPH_COUNT][GLYPH_8];
extern const uint16_t RUSSIAN_16X16[GLYPH_COUNT][GLYPH_16];

// Japanese Katakana
extern const uint8_t KATAKANA_8X8[GLYPH_COUNT][GLYPH_8];
extern const uint16_t KATAKANA_16X16[GLYPH_COUNT][GLYPH_16];

// Thai
extern const uint8_t THAI_8X8[GLYPH_COUNT][GLYPH_8];
extern const uint16_t THAI_16X16[GLYPH_COUNT][GLYPH_16];

// Get 8x8 glyph table for set. Returns ASCII on invalid set
const uint8_t (*glyphs_get_8x8(GlyphSet set))[GLYPH_8];

// Get 16x16 glyph table for set. Returns ASCII on invalid set
const uint16_t (*glyphs_get_16x16(GlyphSet set))[GLYPH_16];

// Get glyph set name. Returns "Unknown" on invalid set
const char *glyphs_get_name(GlyphSet set);

#ifdef __cplusplus
}
#endif
#endif /* GLYPHS_H */
