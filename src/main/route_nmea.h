/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#pragma once
#include "settings.h"
enum class route_parse_result {invalid, ignored, updated};
// The caller has checked the NMEA checksum and input priority already.
route_parse_result route_parse_nmea(const char *line, data_source_e source);
