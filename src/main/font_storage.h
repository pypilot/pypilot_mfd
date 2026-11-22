/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#pragma once
#include <cstddef>
#include <cstdint>
#include "font_config.h"

constexpr int FONT_MIN=32, FONT_MAX=126;
inline constexpr uint16_t font_sizes[]={MFD_FONT_SIZES};
constexpr int FONT_COUNT=sizeof font_sizes/sizeof *font_sizes;

struct character { uint16_t w,h; };
struct raster_glyph {
    uint32_t offset;
    uint16_t compressed_size; // bit 15: stored clockwise quarter turn
    uint16_t rle_size;
};
struct font {
    uint16_t h,baseline;
    const character *font_data;
    const raster_glyph *raster; // null selects the common quadratic outlines
};
extern const font fonts[FONT_COUNT];

// Produce the unrotated, byte-per-pixel 0..7 coverage for cache construction.
// Includes the existing h<11 monochrome policy. No display/framebuffer state
// is accessed, and no persistent glyph/phase cache is maintained here.
bool font_render_glyph(int font_index,unsigned char code,uint8_t *output,size_t capacity);
bool font_uses_raster(int font_index);
size_t font_storage_bytes();
