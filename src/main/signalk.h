/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#pragma once
#include <string>
#include "output_source.h"

void signalk_poll();
void signalk_send(std::string key, float value);
// item is a display_item_e; value uses the MFD's display units.
void signalk_send_instrument(int item, float value, OutputSource origin);
void signalk_subscribe();
std::string signalk_output_status();
