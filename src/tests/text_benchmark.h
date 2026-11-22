/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#pragma once
#include "graphics_benchmark.h"

// Shared Linux/ESP32 demo and timing workload. The text is translated, not
// rotated with the orbit. Quarter-turn display rotation is still supported.
void graphics_text_preview(float angle,bool fractional,int font_height,const std::string &text,int rotation=0);
void graphics_text_benchmark(FILE *out,graphics_benchmark_options options={},int rotation=0,const std::string &text="12.3",int requested_font=0);
void graphics_text_cache_benchmark(FILE *out,graphics_benchmark_options options={},int rotation=0,const std::string &text="12.3",int requested_font=0);
