/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#pragma once
#include <string>

// One LittleFS-like directory for every Linux display mode. Copy a legacy
// profile on first use, preserving the original and any existing shared files.
std::string linux_shared_data_dir(const std::string &user_home, const std::string &legacy_state_home = "");
