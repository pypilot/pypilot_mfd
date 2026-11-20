/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#pragma once
#include <string>
#include <cstddef>
#include <vector>
#include <rapidjson/document.h>
#include "draw.h"

inline constexpr size_t dashboard_max_pages = 32;
inline constexpr size_t dashboard_max_bytes = 128 * 1024;

// Wire names are stable and independent of enum numbering and display labels.
struct dashboard_measurement {
    const char *id, *label, *units;
    int item, decimals;
    double scale;
    bool circular, history;
};
extern const dashboard_measurement dashboard_measurements[];
extern const size_t dashboard_measurement_count;
const dashboard_measurement *dashboard_measurement_find(const std::string &id);
bool dashboard_widget_allowed(const std::string &type, const dashboard_measurement &measurement);
std::string dashboard_default_layout();
// Empty for custom pages; otherwise the immutable A-Z template identifier.
std::string dashboard_builtin_page(const rapidjson::Value &page);
// Built-ins keep A-Z regardless of saved order; custom pages use AA, AB, ...
std::vector<std::string> dashboard_page_letters(const rapidjson::Value &pages);
color_e dashboard_text_color(const std::string &name);
std::string dashboard_default_label(const rapidjson::Value &widget);
// Upgrade legacy fill defaults to version 2 and omit false fill, automatic
// labels/default colors and null object properties. Keep positional array nulls.
bool dashboard_normalize_layout(rapidjson::Value &config, rapidjson::Document::AllocatorType &allocator,
                                std::string &error);
bool dashboard_validate_layout(const rapidjson::Value &config, std::string &error);
unsigned dashboard_layout_revision();
std::string dashboard_load_layout(unsigned *revision = nullptr);
bool dashboard_store_layout(rapidjson::Value &config, rapidjson::Document::AllocatorType &allocator, std::string &error,
                            unsigned expected_revision = 0, unsigned *stored_revision = nullptr);
bool dashboard_edit_page(const std::string &selector, bool remove, std::string &result, std::string &error);
