/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#pragma once
#include <cstddef>
#include <string>

struct route_display_values {
    float vmg;
    std::string range, ttg;
};
const route_display_values &display_route_values();

struct pypilot_display_field {
    const char *id, *label, *key;
    int digits;
    bool expanding, command;
};
extern const pypilot_display_field pypilot_display_fields[];
extern const size_t pypilot_display_field_count;
const pypilot_display_field *display_pypilot_field(const std::string &id);
// Bind route/pypilot fields to the same values and formatting on LCD and web.
bool display_field_value(const std::string &id, float &value, std::string &text, std::string *units = nullptr);
std::string display_time_text(float value);
std::string display_position_text(float value, bool latitude, std::string &units);
