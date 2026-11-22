/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#pragma once
#include <string>
#include "hardware.h"

#define DRAW_LCD_H_RES (hardware.width)
#define DRAW_LCD_V_RES (hardware.height)


#include "color_scheme.h"

void draw_setup(int rotation);
void draw_thick_line(int x1, int y1, int x2, int y2, int w);
#ifdef MFD_THICK_LINE_BENCHMARK
// Test-only dispatch, resolved once outside the timed loop. Production uses
// the pixel implementation unless MFD_THICK_LINE_METHOD is explicitly set.
enum class thick_line_method { pixels, triangles, scanlines };
using thick_line_function = void (*)(int, int, int, int, int);
thick_line_function draw_thick_line_implementation(thick_line_method method);
#endif
void draw_circle(int x, int y, int r, int thick=0);
void draw_line(int x1, int y1, int x2, int y2, bool convert=true);
// Thin solid line at a fixed palette shade (1..7). Used for subdued tracks;
// keeps the existing antialiased pixel paths unchanged.
void draw_line_shaded(int x0,int y0,int x1,int y1,uint8_t shade);
// Convenience wrapper: round to signed 12.4 (nearest, ties away from zero),
// then call draw_line_fixed16. Nonfinite or out-of-range rounded inputs draw
// nothing. Integer coordinates still denote pixel centers.
void draw_line_fp(float x1, float y1, float x2, float y2);
void draw_box(int x, int y, int w, int h, bool invert=false);
void draw_triangle(int x1, int y1, int x2, int y2, int x3, int y3);
// Same float-to-Q4 conversion as draw_line_fp. Zero-area filled triangles
// draw nothing; the fixed16 boundary and scanline pixels never overlap.
void draw_triangle_fp(float x1, float y1, float x2, float y2, float x3, float y3);
// Signed Q4 coordinates: pass pixels * 16 (e.g. 10.25 pixels = 164).
// Range: -2048..2047.9375 pixels. Working values are 32-bit; triangle setup
// widens products where needed to avoid overflow.
constexpr int DRAW_FIXED_FRACTION_BITS=4;
constexpr int DRAW_FIXED_SCALE=1<<DRAW_FIXED_FRACTION_BITS;
void draw_line_fixed16(int16_t x0,int16_t y0,int16_t x1,int16_t y1);
void draw_triangle_fixed16(int16_t x0,int16_t y0,int16_t x1,int16_t y1,int16_t x2,int16_t y2);
// Experimental upper/lower scanline fill, then ordinary AA outside edges.
// This intentionally overlaps edge/fill writes, unlike draw_triangle_fixed16.
void draw_triangle_split_fixed16(int16_t x0,int16_t y0,int16_t x1,int16_t y1,int16_t x2,int16_t y2);
void draw_triangle_split_fp(float x0,float y0,float x1,float y1,float x2,float y2);
#ifdef MFD_TRIANGLE_AUDIT
// Correctness-test build only; the normal renderer/benchmark has no observer.
using draw_write_observer = void (*)(bool scanline,int x,int y,int count);
void draw_observe_writes(draw_write_observer observer);
// 1: boundary only, 2: solid interior only, 3: both in one traversal.
void draw_triangle_fixed16_pass(int16_t x0,int16_t y0,int16_t x1,int16_t y1,int16_t x2,int16_t y2,unsigned passes);
#endif
int draw_min_font_height();
bool draw_set_font(int &ht);
// Select a listed size containing the requested glyphs. The hybrid font
// currently provides the same supported characters at every listed size.
bool draw_set_font(int &ht, const std::string &text);
int draw_text_width(const std::string &str);
int draw_text_height(const std::string &str);
void draw_text(int x, int y, const std::string &str);
// Separate bitmap-coverage interpolation path. The origin is signed 12.4;
// glyph metrics/advances remain unchanged. Whole-pixel origins use draw_text.
void draw_text_fixed16(int16_t x,int16_t y,const std::string &str);
// Pixel-coordinate convenience wrapper, with the same rounding/range policy
// as draw_line_fp. Blends glyph coverage, not RGB color-channel subpixels.
void draw_text_fp(float x,float y,const std::string &str);
#ifdef MFD_THICK_LINE_BENCHMARK
// Previous unrotated-RLE implementation, for like-for-like timing only.
void draw_text_previous_fixed16(int16_t x,int16_t y,const std::string &str);
// Benchmark cold glyph construction without changing display rotation.
void draw_reset_glyph_cache();
#endif
void draw_color(color_e color);
void draw_clear(bool display_on);
void draw_send_buffer();
