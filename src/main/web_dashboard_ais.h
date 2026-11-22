/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#pragma once
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>

class ais_track;
// Called on the application task, where AIS input and LCD rendering also run.
// Build one bounded snapshot per poll, then share its serialization across clients.
// Track views are valid only until the next AIS update; consume synchronously.
struct dashboard_ais_snapshot {
    std::string own;
    std::map<int, std::string> targets;
    std::map<int, const ais_track *> tracks;
    size_t total = 0;
};
struct dashboard_ais_client {
    struct track_cursor { uint64_t revision=0, time=0; };
    int64_t last_poll = -1000000;
    bool reset = true;
    std::string own;
    std::map<int, uint64_t> seen;
    std::map<int, track_cursor> tracks;
    size_t total = 0;
};
dashboard_ais_snapshot dashboard_ais_collect(uint64_t now);
std::string dashboard_ais_update(dashboard_ais_client &, const dashboard_ais_snapshot &);
