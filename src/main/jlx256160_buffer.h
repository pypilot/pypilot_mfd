/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#pragma once
#include <cstdint>
#include "hardware.h"

// The LCD stores four vertically adjacent pixels in each byte; drawing uses
// four horizontal pixels per byte. Inversion is specialized at compile time.
template<bool Invert>
static void jlx_pack_buffer(const uint8_t *source, uint8_t *destination)
{
    constexpr int stride = JLX_LCD_WIDTH / 4;
    for (int x = 0; x < JLX_LCD_WIDTH; ++x) {
        const unsigned shift = (x & 3) * 2;
        const uint8_t *column = source + x / 4;
        for (int y = 0; y < JLX_LCD_HEIGHT; y += 4, column += 4*stride) {
            // Four fixed row offsets avoid a loop and repeated pixel-address
            // calculations for each output byte, including at -Os.
            uint8_t packed = ((column[0] >> shift) & 3)
                | (((column[stride] >> shift) & 3) << 2)
                | (((column[2*stride] >> shift) & 3) << 4)
                | (((column[3*stride] >> shift) & 3) << 6);
            if constexpr (Invert) packed = uint8_t(~packed);
            *destination++ = packed;
        }
    }
}
