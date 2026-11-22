/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#pragma once
#include <cmath>
#include <cstdint>
#include <map>
#include <string>
#include "ais_track.h"

inline constexpr float ais_ranges[] = {.5f, 1, 2, 5, 10};
inline constexpr int ais_range_count = sizeof ais_ranges / sizeof *ais_ranges;
int ais_range_index(float range);

struct ais_own_ship {
    float lat = NAN, lon = NAN, sog = NAN, cog = NAN;
    bool valid() const { return std::isfinite(lat) && std::isfinite(lon) &&
                               std::abs(lat) <= 90 && std::abs(lon) <= 180; }
    bool motion_valid() const { return std::isfinite(sog) && sog >= 0 &&
                                      (sog == 0 || std::isfinite(cog)); }
};
ais_own_ship ais_get_own_ship();

struct ship
{
    int mmsi = 0;
    uint64_t timestamp = 0;

    std::string status;
    
    float lat = NAN, lon = NAN, sog = NAN, cog = NAN, hdg = NAN, rot = NAN;
    std::string name, callsign, shiptype;
    int to_bow = 0, to_stern = 0, to_port = 0, to_starboard = 0;

    int draught = 0;

    std::string destination;

    float cpa = NAN, tcpa = NAN, dist = NAN;
    float east = NAN, north = NAN; // Predicted position relative to own ship, in nmi.
    ais_track track;
    void position_updated(uint64_t now);
    bool fresh(uint64_t now) const;
    bool approaching(float range) const;

    float simple_x(float slon);
    float simple_y(float slat);
    void compute(float slat, float slon, float ssog, float scog, uint64_t t0);
};

extern std::map<int, ship> ships;
void ais_poll();
bool ais_parse_line(const char *line, data_source_e source);
