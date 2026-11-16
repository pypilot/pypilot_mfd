/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#pragma once
#include <string>
void rs422_serial_setup();
void rs422_serial_poll();
bool rs422_serial_write(unsigned port, const char *line);
std::string rs422_serial_status(unsigned port);
