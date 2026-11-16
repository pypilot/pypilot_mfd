/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@proton.me>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#pragma once
#include <cstddef>
#include <string>

struct WebAsset {
    const char *data = nullptr;
    size_t size = 0;
    const char *content_type = "application/octet-stream";
};
WebAsset web_asset(std::string path);
// Call application functions from the application's thread on Linux. Transport
// workers only handle sockets, immutable assets, and queued strings.
std::string web_current_json();
std::string web_display_data_json();
std::string web_settings_json();
std::string web_info_json(const std::string &address);
std::string web_sensors_json();
std::string web_display_pages_html();
bool web_apply_message(const std::string &message, std::string &error);
std::string web_error_json(const std::string &message);
