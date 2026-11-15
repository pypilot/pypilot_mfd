/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include <array>
#include <cassert>
#include "jlx256160_buffer.h"

int main()
{
    constexpr int size = JLX_LCD_WIDTH * JLX_LCD_HEIGHT / 4;
    std::array<uint8_t, size> source{}, normal{}, inverted{};
    for (int y = 0; y < JLX_LCD_HEIGHT; ++y)
        for (int x = 0; x < JLX_LCD_WIDTH; ++x)
            source[(y*JLX_LCD_WIDTH+x)/4] |= ((x+2*y+y/4)%4) << (2*(x%4));
    jlx_pack_buffer<false>(source.data(), normal.data());
    jlx_pack_buffer<true>(source.data(), inverted.data());
    for (int x = 0; x < JLX_LCD_WIDTH; ++x)
        for (int y = 0; y < JLX_LCD_HEIGHT; ++y) {
            const int i = x*(JLX_LCD_HEIGHT/4)+y/4;
            assert(((normal[i] >> (2*(y%4))) & 3) == (x+2*y+y/4)%4);
            assert(inverted[i] == uint8_t(~normal[i]));
        }
    source.fill(0);
    jlx_pack_buffer<false>(source.data(), normal.data());
    jlx_pack_buffer<true>(source.data(), inverted.data());
    for (int i = 0; i < size; ++i) assert(normal[i] == 0 && inverted[i] == 255);
}
