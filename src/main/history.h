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
#include <list>
#include <string>
#include <vector>
#include <limits>

struct history_element {
    float value;
    int64_t time; // seconds on the local clock; restored history can precede boot
    history_element(float _value, int64_t _time) : value(_value), time(_time) {}
};

enum history_range_e {MINUTE_5, HOUR, DAY, MONTH, YEAR, HISTORY_RANGE_COUNT};

void history_setup();
void history_poll();
void history_put(display_item_e item, float value);
void history_set_time(uint32_t date, int hour, int minute, float second);
std::string history_get_data(display_item_e item, history_range_e range);

// Immutable, oldest-first snapshot for web readers. Sequence distinguishes a
// gap and a reading recorded in the same second. Times use the backend clock.
struct history_sample {
    int64_t time;
    uint64_t sequence;
    float value;
};
struct history_snapshot {
    bool supported = false;
    int64_t now = 0, duration = 0;
    float high = std::numeric_limits<float>::quiet_NaN();
    float low = std::numeric_limits<float>::quiet_NaN();
    std::vector<history_sample> points;
};
history_snapshot history_get_snapshot(display_item_e item, history_range_e range);

std::list<history_element> *history_find(display_item_e item, int r, int &total_seconds, float &high, float &low, int64_t *now = nullptr);
std::string history_get_label(history_range_e range);

extern int history_display_range;

// Optional configuration, before history_setup(). Existing callers need no changes.
// bank_address_mask describes address bits above the two-byte word address:
// 24LC512: capacity=65536, page_size=128, address=0x51, mask=0.
// M24M01E-F: capacity=131072, page_size=256, address=0x50, mask=1.
struct history_storage_config {
    uint32_t capacity = 65536;
    uint16_t page_size = 128;
    uint8_t address = 0x51;
    uint8_t bank_address_mask = 0;
};

// A retained clock must continue the persisted session's seconds, including
// sleep. The default ESP backend checks deep-sleep reset and a four-byte RTC
// session cookie. An external RTC or simulator can supply these operations.
// Successful writes must have completed their internal programming cycle.
struct history_backend {
    void *context = nullptr;
    bool (*read)(void *, uint32_t, uint8_t *, size_t) = nullptr;
    bool (*write)(void *, uint32_t, const uint8_t *, size_t) = nullptr;
    int64_t (*seconds)(void *) = nullptr;
    bool (*clock_retained)(void *) = nullptr;
};

bool history_configure(const history_storage_config &, const history_backend * = nullptr);

struct history_statistics {
    uint64_t sample_writes = 0;
    uint64_t metadata_writes = 0;
    uint64_t write_failures = 0;
    uint64_t crc_rejections = 0;
    uint64_t forced_evictions[HISTORY_RANGE_COUNT] = {};
    uint64_t deferred_evictions = 0;
    uint64_t generation_reclaims = 0;
    uint64_t unrepresentable_values = 0;
    uint64_t slot_searches = 0;
    uint64_t max_search_nodes = 0;
    uint32_t data_slots = 0;
    uint32_t metadata_slots = 0;
    bool storage_available = false;
    bool absolute_time_known = false;
};

history_statistics history_get_statistics();
