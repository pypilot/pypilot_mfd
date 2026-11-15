/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#pragma once
#include <cstdint>

#define EXTIO_LED     1
#define EXTIO_DISP        2
#define EXTIO_BL      4
#define EXTIO_ENA_USB         8
#define EXTIO_ENA_NMEA0      16
#define EXTIO_ENA_NMEA1      32
#define EXTIO_ENA_NMEA2      64
#define EXTIO_ENA_NMEA  128

bool extio_set(uint8_t val, bool on=true);
bool extio_clr(uint8_t val);
void extio_hold(uint8_t val);
void extio_poll();
void extio_setup();

