/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#pragma once

// Nominal font sizes at or below this value use lossless raster glyphs.
// Changing this integer regenerates fonts.h in both the Linux and IDF builds.
#ifndef FONT_RASTER_MAX_SIZE
#define FONT_RASTER_MAX_SIZE 14
#endif

// Keep cache keys restricted to these sizes, even for scalable outlines.
#define MFD_FONT_SIZES 8, 9, 10, 11, 12, 13, 14, 18, 21, 24, 30, 36, 42, 52, 66, 82, 108, 134, 162, 200, 260, 340
