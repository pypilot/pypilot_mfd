/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#pragma once
#include "output_source.h"

bool nmea_parse_line(const char*, data_source_e, OutputSource origin = OutputSource::none);
void nmea_write_wifi(const char *buf, OutputSource origin);
void nmea_send(const char *buf);
void nmea_poll();
