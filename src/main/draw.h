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


enum color_e {WHITE, RED, GREEN, BLUE, CYAN, MAGENTA, YELLOW, GREY, ORANGE, BLACK, COLOR_COUNT};

void draw_setup(int rotation);
void draw_thick_line(int x1, int y1, int x2, int y2, int w);
void draw_circle(int x, int y, int r, int thick=0);
void draw_line(int x1, int y1, int x2, int y2, bool convert=true);
void draw_box(int x, int y, int w, int h, bool invert=false);
void draw_triangle(int x1, int y1, int x2, int y2, int x3, int y3);
bool draw_set_font(int &ht);
// Also require the glyphs in text; large numeric-only fonts remain available
// for numbers while words fall back to a font containing their letters.
bool draw_set_font(int &ht, const std::string &text);
int draw_text_width(const std::string &str);
int draw_text_height(const std::string &str);
void draw_text(int x, int y, const std::string &str);
void draw_color(color_e color);
void draw_clear(bool display_on);
void draw_send_buffer();
