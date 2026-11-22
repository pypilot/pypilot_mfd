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

struct ais_track_point {
    float lat,lon;
    uint64_t time;
};

// Reported positions only: never feed dead-reckoned display positions back
// into the history. Allocate lazily, prefer PSRAM, and release expired tracks.
class ais_track {
public:
    static constexpr uint64_t interval_us=15000000ULL, window_us=900000000ULL;
    static constexpr size_t capacity=61;
    ais_track()=default;
    ais_track(const ais_track &);
    ais_track(ais_track &&) noexcept;
    ais_track &operator=(ais_track other) noexcept;
    ~ais_track();
    void record(float lat,float lon,uint64_t now);
    void expire(uint64_t now);
    void clear();
    size_t size() const { return count_; }
    uint64_t revision() const { return revision_; }
    const ais_track_point &operator[](size_t index) const;
private:
    struct storage { ais_track_point points[capacity]; };
    static storage *allocate();
    void swap(ais_track &) noexcept;
    storage *data_=nullptr;
    uint8_t first_=0,count_=0;
    uint64_t revision_=0;
};

// Clip a relative-coordinate segment to the circular radar plot.
bool ais_clip_track(float &x0,float &y0,float &x1,float &y1,float radius);
