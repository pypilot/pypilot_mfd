/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#pragma once

// Float-coordinate convenience wrappers, included by draw.cpp.
// Conversion happens once; the fixed16 routines own all rasterization.
#include <algorithm>
#include <cmath>

void draw_line_fp(float x0,float y0,float x1,float y1)
{
    x0=roundf(x0*DRAW_FIXED_SCALE); y0=roundf(y0*DRAW_FIXED_SCALE);
    x1=roundf(x1*DRAW_FIXED_SCALE); y1=roundf(y1*DRAW_FIXED_SCALE);
    // These comparisons also reject NaN/infinity before any integer cast.
    // Reject overflow rather than wrapping or clamping the line's geometry.
    if (!(x0>=INT16_MIN && x0<=INT16_MAX && y0>=INT16_MIN && y0<=INT16_MAX &&
          x1>=INT16_MIN && x1<=INT16_MAX && y1>=INT16_MIN && y1<=INT16_MAX)) return;
    draw_line_fixed16(int16_t(x0),int16_t(y0),int16_t(x1),int16_t(y1));
}

void draw_triangle_fp(float x0,float y0,float x1,float y1,float x2,float y2)
{
    x0=roundf(x0*DRAW_FIXED_SCALE); y0=roundf(y0*DRAW_FIXED_SCALE);
    x1=roundf(x1*DRAW_FIXED_SCALE); y1=roundf(y1*DRAW_FIXED_SCALE);
    x2=roundf(x2*DRAW_FIXED_SCALE); y2=roundf(y2*DRAW_FIXED_SCALE);
    if (!(x0>=INT16_MIN && x0<=INT16_MAX && y0>=INT16_MIN && y0<=INT16_MAX &&
          x1>=INT16_MIN && x1<=INT16_MAX && y1>=INT16_MIN && y1<=INT16_MAX &&
          x2>=INT16_MIN && x2<=INT16_MAX && y2>=INT16_MIN && y2<=INT16_MAX)) return;
    draw_triangle_fixed16(int16_t(x0),int16_t(y0),int16_t(x1),int16_t(y1),int16_t(x2),int16_t(y2));
}

void draw_triangle_split_fp(float x0,float y0,float x1,float y1,float x2,float y2)
{
    x0=roundf(x0*DRAW_FIXED_SCALE); y0=roundf(y0*DRAW_FIXED_SCALE);
    x1=roundf(x1*DRAW_FIXED_SCALE); y1=roundf(y1*DRAW_FIXED_SCALE);
    x2=roundf(x2*DRAW_FIXED_SCALE); y2=roundf(y2*DRAW_FIXED_SCALE);
    if (!(x0>=INT16_MIN && x0<=INT16_MAX && y0>=INT16_MIN && y0<=INT16_MAX &&
          x1>=INT16_MIN && x1<=INT16_MAX && y1>=INT16_MIN && y1<=INT16_MAX &&
          x2>=INT16_MIN && x2<=INT16_MAX && y2>=INT16_MIN && y2<=INT16_MAX)) return;
    draw_triangle_split_fixed16(int16_t(x0),int16_t(y0),int16_t(x1),int16_t(y1),int16_t(x2),int16_t(y2));
}
