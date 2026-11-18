/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

/* Simulated, destructive history recovery tests. No wall-clock sleeps or files.
 *
 * Build/run from src:
 *   make -C tests testhistory
 *   tests/testhistory --quick
 *   tests/testhistory --full
 *
 * --full includes two 400-day streams (dated and relative), every second.
 * --filter TEXT
 * selects tests by name. The mock retains only EEPROM bytes and the explicitly
 * retained external clock across history_setup(); all history RAM is destroyed.
 */
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <functional>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include "settings.h"
#include "display.h"
#include "history.h"
#include "rapidjson/document.h"

namespace {
bool full = true;
uint64_t checks = 0;
constexpr int64_t DAY_SECONDS = 86400;
constexpr int64_t UTC_2024 = 126230400; // independently checked using timegm below
constexpr int64_t UNIX_2020 = 1577836800;
const display_item_e basic_items[] = {WIND_SPEED, BAROMETRIC_PRESSURE, DEPTH, GPS_SPEED, WATER_SPEED};
const display_item_e all_items[] = {
    WIND_SPEED, BAROMETRIC_PRESSURE, DEPTH, GPS_SPEED, WATER_SPEED,
    WIND_ANGLE, TRUE_WIND_SPEED, TRUE_WIND_ANGLE, GPS_HEADING,
    AIR_TEMPERATURE, RELATIVE_HUMIDITY, AIR_QUALITY, BATTERY_VOLTAGE,
    WATER_TEMPERATURE, COMPASS_HEADING, PITCH, HEEL, RATE_OF_TURN, RUDDER_ANGLE
};
const int64_t spans[] = {300, 3600, 86400, 2592000, 31536000};

#define CHECK(expression) do { ++checks; if (!(expression)) \
    throw std::runtime_error(std::string(__FILE__) + ":" + std::to_string(__LINE__) + \
                             ": " #expression); } while (0)

struct Device {
    std::vector<uint8_t> memory;
    std::vector<uint64_t> wear;
    uint16_t page;
    uint16_t cycle_unit;
    int64_t clock = 0, utc = UTC_2024;
    bool retained = false, powered = true, reject_reads = false;
    int64_t fail_after = -1;
    unsigned cut_bytes = 0;
    bool mixed_cut = false;
    uint64_t writes = 0, reads = 0;

    explicit Device(uint32_t capacity = 65536, uint16_t page_size = 128,
                    uint16_t write_unit = 128)
        : memory(capacity, 0xff), wear((capacity + write_unit - 1) / write_unit),
          page(page_size), cycle_unit(write_unit) {}

    static bool read(void *context, uint32_t address, uint8_t *data, size_t length) {
        Device &d = *static_cast<Device *>(context);
        ++d.reads;
        if (!d.powered || d.reject_reads || address + length > d.memory.size()) return false;
        std::copy_n(d.memory.data() + address, length, data);
        return true;
    }
    static bool write(void *context, uint32_t address, const uint8_t *data, size_t length) {
        Device &d = *static_cast<Device *>(context);
        CHECK(length == 8);
        CHECK(address % 8 == 0);
        CHECK(address + length <= d.memory.size());
        CHECK(address / d.page == (address + length - 1) / d.page);
        if (!d.powered) return false;
        ++d.writes;
        for (size_t unit = address / d.cycle_unit;
             unit <= (address + length - 1) / d.cycle_unit; ++unit)
            ++d.wear[unit];
        if (d.fail_after == 0) {
            for (size_t i = 0; i < length; ++i)
                if (d.mixed_cut ? ((i + d.cut_bytes) % 3 != 0) : (i < d.cut_bytes))
                    d.memory[address + i] = data[i];
            d.powered = false;
            return false;
        }
        if (d.fail_after > 0) --d.fail_after;
        std::copy_n(data, length, d.memory.data() + address);
        return true;
    }
    static int64_t seconds(void *context) { return static_cast<Device *>(context)->clock; }
    static bool clock_retained(void *context) { return static_cast<Device *>(context)->retained; }

    void boot(bool continue_clock = false, int64_t off_seconds = 0) {
        utc += off_seconds;
        clock = continue_clock ? clock + off_seconds : 0;
        retained = continue_clock;
        powered = true;
        fail_after = -1;
        history_storage_config config;
        config.capacity = static_cast<uint32_t>(memory.size());
        config.page_size = page;
        history_backend io;
        io.context = this;
        io.read = read;
        io.write = write;
        io.seconds = seconds;
        io.clock_retained = clock_retained;
        CHECK(history_configure(config, &io));
        history_setup();
    }
    void advance(int64_t seconds_) { clock += seconds_; utc += seconds_; }
    void gps() {
        std::time_t absolute = static_cast<std::time_t>(utc + UNIX_2020);
        std::tm tm{};
        CHECK(gmtime_r(&absolute, &tm) != nullptr);
        uint32_t date = static_cast<uint32_t>(tm.tm_mday * 10000 +
                                             (tm.tm_mon + 1) * 100 + tm.tm_year % 100);
        history_set_time(date, tm.tm_hour, tm.tm_min, static_cast<float>(tm.tm_sec));
    }
};

struct Snapshot {
    std::vector<history_element> points;
    float high = 0, low = 0;
};

Snapshot snapshot(display_item_e item, int bin)
{
    Snapshot s;
    int total = -1;
    auto *points = history_find(item, bin, total, s.high, s.low);
    CHECK(total == spans[bin]);
    if (points) s.points.assign(points->begin(), points->end());
    return s;
}

size_t finite_count(const Snapshot &s)
{
    return static_cast<size_t>(std::count_if(s.points.begin(), s.points.end(),
                            [](const history_element &p) { return std::isfinite(p.value); }));
}

void valid_series(Device &d, display_item_e item, int bin)
{
    Snapshot s = snapshot(item, bin);
    int64_t previous = INT64_MAX;
    for (const auto &p : s.points) {
        CHECK(p.time <= previous);
        CHECK(p.time <= d.clock);
        CHECK(d.clock - p.time < spans[bin]);
        CHECK(std::isfinite(p.value) || std::isnan(p.value));
        previous = p.time;
    }
    if (!s.points.empty()) {
        CHECK(std::isfinite(s.high));
        CHECK(std::isfinite(s.low));
        CHECK(s.high >= s.low);
        for (const auto &p : s.points)
            if (std::isfinite(p.value)) {
                CHECK(s.high + 0.000001f >= p.value);
                CHECK(s.low - 0.000001f <= p.value);
            }
    }
}

float constant_value(display_item_e item, int marker = 0)
{
    if (item == BAROMETRIC_PRESSURE) return 1.01325f + static_cast<float>(marker) * 0.001f;
    if (item == AIR_TEMPERATURE) return -12.25f + static_cast<float>(marker);
    return 10.25f + static_cast<float>(static_cast<int>(item)) + static_cast<float>(marker);
}

void feed(Device &d, int64_t seconds, int marker = 0, size_t types = 5)
{
    for (int64_t t = 0; t < seconds; ++t) {
        for (size_t i = 0; i < types; ++i)
            history_put(basic_items[i], constant_value(basic_items[i], marker));
        if ((t % 61) == 0) history_poll();
        d.advance(1);
    }
}

void compare_recovered(const Snapshot &old, const Snapshot &restored,
                       int64_t shift, int64_t now, int bin, float tolerance)
{
    std::vector<history_element> expected;
    for (const auto &p : old.points)
        if (std::isfinite(p.value) && now - (p.time + shift) < spans[bin] &&
            p.time + shift <= now)
            expected.emplace_back(p.value, p.time + shift);
    std::vector<history_element> actual;
    for (const auto &p : restored.points)
        if (std::isfinite(p.value)) actual.push_back(p);
    CHECK(actual.size() == expected.size());
    for (size_t i = 0; i < actual.size(); ++i) {
        CHECK(actual[i].time == expected[i].time);
        CHECK(std::abs(actual[i].value - expected[i].value) <= tolerance);
    }
}

void test_reset_matrix()
{
    for (bool retained : {false, true})
        for (bool gps_before : {false, true})
            for (bool gps_after : {false, true}) {
                Device d;
                d.boot();
                feed(d, 7200);
                if (gps_before) d.gps(); // exercise anchoring existing relative data
                feed(d, 3600);
                std::array<std::array<Snapshot, 5>, 5> before;
                for (size_t item = 0; item < 5; ++item)
                    for (int bin = HOUR; bin <= YEAR; ++bin)
                        before[item][bin] = snapshot(basic_items[item], bin);
                int64_t old_clock = d.clock;
                d.boot(retained, 120);
                if (gps_after) d.gps();
                CHECK(history_get_statistics().storage_available);
                CHECK(history_get_statistics().absolute_time_known ==
                      ((retained && gps_before) || gps_after));
                bool recovered = retained || (gps_before && gps_after);
                for (size_t item = 0; item < 5; ++item) {
                    CHECK(finite_count(snapshot(basic_items[item], MINUTE_5)) == 0);
                    for (int bin = HOUR; bin <= YEAR; ++bin) {
                        Snapshot restored = snapshot(basic_items[item], bin);
                        if (recovered)
                            compare_recovered(before[item][bin], restored,
                                              retained ? 0 : -old_clock - 120,
                                              d.clock, bin, 0.0051f);
                        else
                            CHECK(finite_count(restored) == 0);
                        valid_series(d, basic_items[item], bin);
                    }
                }
                // Continue with a new signal, pin it if necessary, then reset
                // again in the opposite clock-retention mode.
                feed(d, 7200, 3);
                d.gps();
                Snapshot latest = snapshot(WIND_SPEED, HOUR);
                old_clock = d.clock;
                d.boot(!retained, 31);
                d.gps();
                compare_recovered(latest, snapshot(WIND_SPEED, HOUR),
                                  !retained ? 0 : -old_clock - 31, d.clock, HOUR, 0.0051f);
                CHECK(history_get_statistics().storage_available);
            }
}

void test_sampling_and_json()
{
    Device d;
    d.boot();
    for (int t = 0; t <= 7200; ++t) {
        history_put(WIND_SPEED, 10.0f + static_cast<float>(t % 600) / 100.0f);
        history_put(BAROMETRIC_PRESSURE, 1.01325f);
        if (t != 7200) d.advance(1);
    }
    Snapshot s = snapshot(WIND_SPEED, HOUR);
    CHECK(finite_count(s) == 80);
    for (const auto &point : s.points) {
        CHECK(point.time % 45 == 0);
        double expected = 0;
        for (int64_t t = point.time - 44; t <= point.time; ++t)
            expected += 10.0 + static_cast<double>(t % 600) / 100.0;
        expected /= 45;
        CHECK(std::abs(point.value - expected) < 0.00001);
    }
    CHECK(s.high > 15.9f);
    CHECK(s.low <= 10.01f);
    Snapshot pressure = snapshot(BAROMETRIC_PRESSURE, HOUR);
    for (const auto &p : pressure.points)
        CHECK(std::abs(p.value - 1.01325f) < 0.000001f);
    history_put(WIND_SPEED, NAN);
    history_put(WIND_SPEED, NAN);
    auto before_json = snapshot(WIND_SPEED, HOUR);
    std::string json = history_get_data(WIND_SPEED, HOUR);
    rapidjson::Document doc;
    doc.Parse(json.c_str());
    CHECK(!doc.HasParseError());
    CHECK(doc["total_time"].GetInt() == 3600);
    CHECK(doc["data"].IsArray());
    CHECK(doc["data"].Size() == before_json.points.size());
    bool gap = false;
    for (const auto &entry : doc["data"].GetArray()) {
        CHECK(entry[0].IsInt64());
        if (entry[1].IsBool()) { CHECK(!entry[1].GetBool()); gap = true; }
    }
    CHECK(gap);
    CHECK(history_get_data(LATITUDE, HOUR) == "{}");
    CHECK(history_get_label(YEAR) == "1y");
    CHECK(history_get_label(static_cast<history_range_e>(99)).empty());
    int total;
    float high, low;
    CHECK(history_find(WIND_SPEED, -1, total, high, low) == nullptr);
    CHECK(history_find(WIND_SPEED, HISTORY_RANGE_COUNT, total, high, low) == nullptr);
    CHECK(history_find(LATITUDE, HOUR, total, high, low) == nullptr);
    d.boot(true);
    pressure = snapshot(BAROMETRIC_PRESSURE, HOUR);
    CHECK(finite_count(pressure) == 80);
    for (const auto &p : pressure.points)
        CHECK(std::abs(p.value - 1.01325f) < 0.000001f);
    CHECK(snapshot(WIND_SPEED, HOUR).high > 15.9f);
    CHECK(snapshot(WIND_SPEED, HOUR).low <= 10.01f);
    d.advance(366 * DAY_SECONDS);
    history_poll();
    for (int bin = MINUTE_5; bin <= YEAR; ++bin)
        CHECK(snapshot(WIND_SPEED, bin).points.empty());
}

void test_web_snapshots_and_angles()
{
    Device d; d.boot();
    auto empty = history_get_snapshot(WIND_SPEED, MINUTE_5);
    CHECK(empty.supported && empty.duration == 300 && empty.points.empty());
    CHECK(std::isnan(empty.high) && std::isnan(empty.low));
    CHECK(!history_get_snapshot(LATITUDE, MINUTE_5).supported);
    for (auto item : {WIND_ANGLE, TRUE_WIND_ANGLE, GPS_HEADING, COMPASS_HEADING}) {
        history_put(item, 0); // First sample starts the averaging bucket.
        d.advance(1); history_put(item, 359);
        d.advance(1); history_put(item, 1);
        d.advance(1); history_put(item, 0);
        auto data = history_get_snapshot(item, MINUTE_5);
        CHECK(data.points.size() >= 2);
        CHECK(std::abs(std::remainder(data.points.back().value, 360.f)) < .001f);
    }
    history_put(WIND_SPEED, 10);
    auto first = history_get_snapshot(WIND_SPEED, MINUTE_5);
    d.advance(1); history_put(WIND_SPEED, 100);
    auto second = history_get_snapshot(WIND_SPEED, MINUTE_5);
    // An extremum changes before the next averaged plot sample is due.
    CHECK(first.points.size() == second.points.size());
    CHECK(first.points.back().sequence == second.points.back().sequence);
    CHECK(first.high == 10 && second.high == 100);
    CHECK(second.low == 10);
    // Reading web snapshots must not invalidate the LCD's returned view.
    int duration; float high, low;
    auto *lcd = history_find(WIND_SPEED, MINUTE_5, duration, high, low);
    CHECK(lcd && !lcd->empty());
    auto count = lcd->size(); auto last = lcd->back().value;
    history_get_snapshot(WIND_SPEED, MINUTE_5);
    CHECK(lcd->size() == count && lcd->back().value == last);
    d.advance(301);
    auto expired = history_get_snapshot(WIND_SPEED, MINUTE_5);
    CHECK(expired.points.empty() && std::isnan(expired.high) && std::isnan(expired.low));
}

void test_calendar_and_clock_corrections()
{
    Device d;
    d.boot();
    history_put(WIND_SPEED, 12);
    for (uint32_t bad : {0U, 10119U, 320124U, 310424U, 290223U, 13124U, 11324U}) {
        history_set_time(bad, 0, 0, 0);
        CHECK(!history_get_statistics().absolute_time_known);
    }
    history_set_time(10124, -1, 0, 0);
    history_set_time(10124, 0, 60, 0);
    history_set_time(10124, 0, 0, NAN);
    history_set_time(10124, 0, 0, 60);
    CHECK(!history_get_statistics().absolute_time_known);
    std::tm tm{};
    tm.tm_year = 124; tm.tm_mon = 0; tm.tm_mday = 1;
    CHECK(static_cast<int64_t>(timegm(&tm)) - UNIX_2020 == UTC_2024);
    d.gps();
    CHECK(history_get_statistics().absolute_time_known);
    uint64_t writes = d.writes;
    for (int i = 0; i < 100; ++i) { d.advance(1); d.gps(); }
    CHECK(d.writes == writes);
    feed(d, 3600);
    Snapshot before = snapshot(WIND_SPEED, HOUR);
    d.utc += 100; // GPS corrects calendar time; the monotonic clock continues
    d.gps();
    Snapshot after = snapshot(WIND_SPEED, HOUR);
    CHECK(!after.points.empty());
    CHECK(after.points.front().time == before.points.front().time - 100);
    d.boot(true);
    CHECK(history_get_statistics().absolute_time_known);
    CHECK(snapshot(WIND_SPEED, HOUR).points.front().time == after.points.front().time);

    // Gregorian leap-day boundaries, independent UTC conversion in the fixture.
    for (int year : {2024, 2025, 2028}) {
        std::tm date{};
        date.tm_year = year - 1900; date.tm_mon = 1; date.tm_mday = 28;
        date.tm_hour = 23; date.tm_min = 59; date.tm_sec = 59;
        d.utc = static_cast<int64_t>(timegm(&date)) - UNIX_2020;
        d.gps();
        uint64_t start = d.writes;
        for (int i = 0; i < 3; ++i) { d.advance(1); d.gps(); }
        CHECK(d.writes == start);
    }
}

void test_wraps_and_sleep()
{
    const int64_t period = INT64_C(1) << 24;
    for (int bin : {HOUR, YEAR}) {
        Device d;
        d.boot();
        d.advance(period * (bin == YEAR ? 60 : 1) - 100);
        feed(d, 250, 0, 2);
        Snapshot before = snapshot(WIND_SPEED, HOUR);
        d.boot(true, 20);
        compare_recovered(before, snapshot(WIND_SPEED, HOUR), 0, d.clock, HOUR, 0.0051f);
        CHECK(finite_count(snapshot(WIND_SPEED, YEAR)) > 0);
        // A full wrap later, a stale hour must not masquerade as recent data.
        d.boot(true, period + 100);
        CHECK(finite_count(snapshot(WIND_SPEED, HOUR)) == 0);
        CHECK(finite_count(snapshot(WIND_SPEED, DAY)) == 0);
        CHECK(finite_count(snapshot(WIND_SPEED, MONTH)) == 0);
        CHECK(finite_count(snapshot(WIND_SPEED, YEAR)) > 0);
        d.boot(true, 366 * DAY_SECONDS);
        for (int range = HOUR; range <= YEAR; ++range)
            CHECK(finite_count(snapshot(WIND_SPEED, range)) == 0);
        feed(d, 4000, 5, 2);
        before = snapshot(WIND_SPEED, HOUR);
        d.boot(true);
        compare_recovered(before, snapshot(WIND_SPEED, HOUR), 0, d.clock, HOUR, 0.0051f);
    }
}

void test_capacity_eviction_and_configuration()
{
    for (uint32_t capacity : {1024U, 1536U, 8192U, 65536U, 131072U}) {
        Device d(capacity, capacity == 131072 ? 256 : 128,
                 capacity == 131072 ? 4 : 128);
        d.boot();
        feed(d, 5000);
        d.gps();
        d.boot(false, 10); // all old dated history is now deferred
        CHECK(finite_count(snapshot(WIND_SPEED, HOUR)) == 0);
        feed(d, 12000, 10);
        auto stats = history_get_statistics();
        CHECK(stats.storage_available);
        if (capacity <= 1536) {
            CHECK(stats.deferred_evictions > 0);
            CHECK(stats.forced_evictions[HOUR] > 0);
        }
        // EEPROM eviction must not shorten the still-running RAM graph.
        CHECK(finite_count(snapshot(WIND_SPEED, HOUR)) == 80);
        unsigned height = 0;
        while ((uint64_t(1) << height) < capacity / 8) ++height;
        CHECK(stats.max_search_nodes <= 8 * height + 8);
        d.boot(true);
        CHECK(finite_count(snapshot(WIND_SPEED, HOUR)) > 0);
        for (int bin = HOUR; bin <= YEAR; ++bin)
            valid_series(d, WIND_SPEED, bin);
    }
    history_storage_config bad;
    bad.capacity = 511;
    CHECK(!history_configure(bad));
    bad.capacity = 65536; bad.page_size = 7;
    CHECK(!history_configure(bad));
    bad.page_size = 128; bad.capacity = 131072;
    CHECK(!history_configure(bad)); // a 17-bit address needs a bank mask
    bad.bank_address_mask = 1; bad.address = 0x50; bad.page_size = 256;
    CHECK(history_configure(bad));
    bad.bank_address_mask = 2;
    CHECK(!history_configure(bad));
    bad.bank_address_mask = 1; bad.address = 0x80;
    CHECK(!history_configure(bad));
}

void test_absent_storage_and_bad_values()
{
    Device d;
    d.reject_reads = true;
    d.boot();
    CHECK(!history_get_statistics().storage_available);
    feed(d, 4000, 0, 1);
    CHECK(finite_count(snapshot(WIND_SPEED, HOUR)) == 80);
    CHECK(d.writes == 0);
    d.gps();
    CHECK(history_get_statistics().absolute_time_known);

    Device good;
    good.boot();
    history_put(WIND_SPEED, std::numeric_limits<float>::max());
    history_put(DEPTH, -100);
    history_put(BAROMETRIC_PRESSURE, 1000); // input must be bars, not hPa
    history_put(GPS_SPEED, INFINITY);
    history_put(WATER_SPEED, -INFINITY);
    CHECK(history_get_statistics().unrepresentable_values == 12);
    good.boot(true);
    CHECK(finite_count(snapshot(WIND_SPEED, HOUR)) == 0);
    CHECK(finite_count(snapshot(DEPTH, HOUR)) == 0);
    CHECK(finite_count(snapshot(BAROMETRIC_PRESSURE, HOUR)) == 0);
}

void test_many_types()
{
    Device d;
    d.boot();
    for (int t = 0; t < 7200; ++t) {
        for (display_item_e item : all_items)
            history_put(item, constant_value(item));
        d.advance(1);
    }
    d.gps();
    d.boot(false, 30);
    d.gps();
    for (display_item_e item : all_items)
        for (int bin = HOUR; bin <= YEAR; ++bin) {
            Snapshot s = snapshot(item, bin);
            CHECK(finite_count(s) > 0);
            for (const auto &p : s.points)
                if (std::isfinite(p.value))
                    CHECK(std::abs(p.value - constant_value(item)) <
                          (item == AIR_QUALITY ? 0.51f : 0.0051f));
            valid_series(d, item, bin);
        }
}

void test_sample_write_interruptions()
{
    Device seed(8192);
    seed.boot();
    feed(seed, 4000, 0, 2);
    const auto image = seed.memory;
    const int64_t clock = seed.clock, utc = seed.utc;
    for (bool retained : {false, true})
        for (bool mix : {false, true})
            for (unsigned cut = 0; cut <= 8; ++cut) {
                Device d(8192);
                d.memory = image; d.clock = clock; d.utc = utc;
                d.boot(true);
                d.advance(100);
                d.fail_after = 0;
                d.cut_bytes = cut;
                d.mixed_cut = mix;
                history_put(WIND_SPEED, 20.25f);
                CHECK(!d.powered);
                CHECK(history_get_statistics().write_failures == 1);
                uint64_t stopped = d.writes;
                history_put(WIND_SPEED, 20.25f);
                CHECK(d.writes == stopped);
                d.boot(retained, 2);
                Snapshot s = snapshot(WIND_SPEED, HOUR);
                if (!retained) CHECK(finite_count(s) == 0);
                else {
                    CHECK(finite_count(s) >= 75);
                    for (const auto &p : s.points)
                        if (std::isfinite(p.value))
                            CHECK(std::abs(p.value - 10.25f) < 0.006f ||
                                  std::abs(p.value - 20.25f) < 0.006f);
                }
                valid_series(d, WIND_SPEED, HOUR);
            }
}

void test_metadata_write_interruptions()
{
    Device seed(8192);
    seed.boot();
    feed(seed, 4000, 0, 2);
    const auto image = seed.memory;
    const int64_t clock = seed.clock, utc = seed.utc;
    uint64_t start = seed.writes;
    seed.gps();
    const uint64_t operations = seed.writes - start;
    CHECK(operations >= 40);
    unsigned cuts = full ? 9 : 3;
    for (uint64_t operation = 0; operation <= operations; ++operation)
        for (unsigned c = 0; c < cuts; ++c) {
            unsigned cut = full ? c : c * 4;
            Device d(8192);
            d.memory = image; d.clock = clock; d.utc = utc;
            d.boot(true);
            d.fail_after = static_cast<int64_t>(operation);
            d.cut_bytes = cut;
            d.gps();
            // Simulate an abrupt shutdown, retaining only a continuous clock.
            d.boot(true, 1);
            d.gps();
            CHECK(finite_count(snapshot(WIND_SPEED, HOUR)) >= 75);
            for (int bin = HOUR; bin <= YEAR; ++bin) {
                CHECK(finite_count(snapshot(WIND_SPEED, bin)) > 0);
                valid_series(d, WIND_SPEED, bin);
            }
            d.boot(false, 1);
            CHECK(finite_count(snapshot(WIND_SPEED, HOUR)) == 0);
            d.gps();
            CHECK(finite_count(snapshot(WIND_SPEED, HOUR)) >= 75);
            for (int bin = HOUR; bin <= YEAR; ++bin)
                CHECK(finite_count(snapshot(WIND_SPEED, bin)) > 0);
        }
}

void test_generation_reuse()
{
    Device d(131072, 256, 4);
    d.boot();
    for (int boot = 0; boot < 300; ++boot) {
        float marker = static_cast<float>(boot + 1);
        history_put(WIND_SPEED, marker);
        d.advance(1);
        d.boot(false, 1);
        CHECK(finite_count(snapshot(WIND_SPEED, HOUR)) == 0);
        if (boot % 19 == 0) {
            d.gps();
            CHECK(finite_count(snapshot(WIND_SPEED, HOUR)) == 0);
            d.boot(false, 1);
        }
        history_put(WIND_SPEED, marker + 0.25f);
        d.advance(1);
        d.boot(true, 1);
        Snapshot s = snapshot(WIND_SPEED, HOUR);
        CHECK(finite_count(s) == 1);
        for (const auto &p : s.points)
            if (std::isfinite(p.value))
                CHECK(std::abs(p.value - marker - 0.25f) < 0.006f);
        d.boot(false, 1);
    }
}

void test_interrupted_generation_reuse()
{
    Device seed(131072, 256, 4);
    seed.boot();
    for (int generation = 0; generation < 128; ++generation) {
        history_put(WIND_SPEED, static_cast<float>(generation + 1));
        seed.advance(1);
        seed.boot(false, 1);
    }
    const auto image = seed.memory;
    const int64_t utc = seed.utc;
    uint64_t before = seed.writes;
    history_put(WIND_SPEED, 500);
    uint64_t operations = seed.writes - before;
    CHECK(history_get_statistics().generation_reclaims > 0);
    CHECK(operations >= 40);
    for (uint64_t operation = 0; operation <= operations; ++operation)
        for (unsigned cut = 0; cut <= 8; cut += full ? 1 : 4) {
            Device d(131072, 256, 4);
            d.memory = image; d.utc = utc;
            d.boot(true);
            d.fail_after = static_cast<int64_t>(operation);
            d.cut_bytes = cut;
            history_put(WIND_SPEED, 500);
            d.boot(true, 1);
            for (int bin = HOUR; bin <= YEAR; ++bin)
                for (const auto &p : snapshot(WIND_SPEED, bin).points)
                    if (std::isfinite(p.value)) CHECK(p.value == 500);
        }
}

void test_multiple_anchors()
{
    Device d(65536);
    d.boot();
    for (int boot = 0; boot < 12; ++boot) {
        history_put(WIND_SPEED, 20.0f + static_cast<float>(boot));
        d.advance(10);
        d.gps();
        CHECK(finite_count(snapshot(WIND_SPEED, YEAR)) == static_cast<size_t>(boot + 1));
        d.boot(false, DAY_SECONDS);
        CHECK(finite_count(snapshot(WIND_SPEED, YEAR)) == 0);
    }
    d.gps();
    Snapshot s = snapshot(WIND_SPEED, YEAR);
    CHECK(finite_count(s) == 12);
    for (const auto &p : s.points)
        if (std::isfinite(p.value)) CHECK(p.value >= 20 && p.value <= 31);
    CHECK(history_get_statistics().absolute_time_known);
}

void test_gaps_idle_and_eeprom_wear()
{
    Device d(65536);
    d.boot();
    history_put(WIND_SPEED, 100);
    for (int i = 0; i < 10; ++i) { d.advance(1); history_put(WIND_SPEED, 100); }
    d.advance(1000);
    history_put(WIND_SPEED, 10);
    Snapshot s = snapshot(WIND_SPEED, HOUR);
    CHECK(s.points.front().value == 10); // do not average across an input outage
    CHECK(std::any_of(s.points.begin(), s.points.end(),
                     [](const history_element &p) { return std::isnan(p.value); }));
    d.boot(true);
    s = snapshot(WIND_SPEED, HOUR);
    CHECK(s.points.front().value == 10); // same-second gap ordering survives scan

    Device noisy;
    noisy.boot();
    for (int i = 0; i < 5000; ++i) {
        history_put(WIND_SPEED, i % 2 ? NAN : 10.25f);
        noisy.advance(1);
    }
    CHECK(snapshot(WIND_SPEED, HOUR).points.size() <= 164);
    CHECK(history_get_statistics().sample_writes < 500);
    noisy.boot(true);
    valid_series(noisy, WIND_SPEED, HOUR);
    CHECK(snapshot(WIND_SPEED, HOUR).points.size() <= 164);

    // Both chips accept an eight-byte request. The future chip cycles two
    // four-byte groups; the current chip cycles its enclosing whole page.
    Device small_cycle(131072, 256, 4);
    small_cycle.boot();
    feed(small_cycle, 100, 0, 1);
    uint64_t cycles = 0;
    for (uint64_t count : small_cycle.wear) cycles += count;
    CHECK(cycles == 2 * small_cycle.writes);
}

void test_absolute_wrap_and_deferred_recovery()
{
    Device d;
    d.boot();
    // Place a GPS fix on either side of the *24-bit* seconds boundary. Dated
    // records use 31 bits, so a cold boot 194 days later cannot alias the hour.
    d.utc = (INT64_C(1) << 24) - 100;
    d.gps();
    feed(d, 5000, 0, 2);
    d.boot(false, (INT64_C(1) << 24) + 100);
    CHECK(finite_count(snapshot(WIND_SPEED, YEAR)) == 0);
    d.gps();
    CHECK(finite_count(snapshot(WIND_SPEED, HOUR)) == 0);
    CHECK(finite_count(snapshot(WIND_SPEED, DAY)) == 0);
    CHECK(finite_count(snapshot(WIND_SPEED, MONTH)) == 0);
    CHECK(finite_count(snapshot(WIND_SPEED, YEAR)) > 0);
    d.boot(false, 366 * DAY_SECONDS);
    d.gps();
    CHECK(finite_count(snapshot(WIND_SPEED, YEAR)) == 0);
}

void test_random_resets_against_clock_oracle()
{
    Device d(8192);
    d.boot();
    const int64_t origin = d.utc;
    uint32_t random = 0x31415926;
    auto next = [&]() { random ^= random << 13; random ^= random >> 17; random ^= random << 5; return random; };
    for (int cycle = 0; cycle < (full ? 128 : 32); ++cycle) {
        int duration = static_cast<int>(next() % 3600 + 100);
        for (int t = 0; t < duration; ++t) {
            float value = 10.0f + static_cast<float>(d.utc - origin) / 10000.0f;
            history_put(WIND_SPEED, value);
            history_put(DEPTH, value + 5);
            d.advance(1);
        }
        if (next() & 1) d.gps();
        d.boot((next() & 1) != 0, next() % 7200);
        if (next() & 1) d.gps();
        CHECK(history_get_statistics().storage_available);
        for (display_item_e item : {WIND_SPEED, DEPTH})
            for (int bin = HOUR; bin <= YEAR; ++bin) {
                Snapshot s = snapshot(item, bin);
                valid_series(d, item, bin);
                for (const auto &p : s.points) {
                    if (!std::isfinite(p.value)) continue;
                    int64_t sample_utc = p.time + d.utc - d.clock;
                    double baseline = 10 + (item == DEPTH ? 5 : 0);
                    double earliest = baseline + static_cast<double>(sample_utc - origin - spans[bin]/80 - 1) / 10000;
                    double latest = baseline + static_cast<double>(sample_utc - origin + (bin == YEAR ? 60 : 0)) / 10000;
                    CHECK(p.value >= earliest - 0.0051);
                    CHECK(p.value <= latest + 0.0051);
                }
            }
    }
}

void test_corruption_and_legacy()
{
    Device d(8192);
    d.boot();
    d.gps();
    feed(d, 5000, 0, 1);
    size_t corrupt = 0;
    for (size_t pos = 0; pos < d.memory.size(); pos += 8)
        if (d.memory[pos + 6] < 12 && (d.memory[pos] & 0x80)) {
            d.memory[pos + 4] ^= 1;
            ++corrupt;
            if (corrupt == 3) break;
        }
    CHECK(corrupt == 3);
    d.boot(true);
    CHECK(history_get_statistics().crc_rejections >= 3);
    CHECK(finite_count(snapshot(WIND_SPEED, HOUR)) >= 75);
    valid_series(d, WIND_SPEED, HOUR);

    // Valid-looking old-format payloads, without a new-format checkpoint,
    // cannot be adopted as new-format history after initialization.
    Device legacy(8192);
    const uint8_t old_payload[] = {0x80, 0x1f, 0x86, 0x07, 0x01, 0x04, 0x00};
    uint8_t old_crc = 0xff;
    for (uint8_t byte : old_payload) {
        old_crc ^= byte;
        for (int bit = 0; bit < 8; ++bit)
            old_crc = static_cast<uint8_t>((old_crc << 1) ^ ((old_crc & 128) ? 0x31 : 0));
    }
    std::copy_n(old_payload, 7, legacy.memory.data() + 8000);
    legacy.memory[8007] = old_crc;
    legacy.boot();
    CHECK(finite_count(snapshot(WIND_SPEED, HOUR)) == 0);
    legacy.gps();
    CHECK(finite_count(snapshot(WIND_SPEED, HOUR)) == 0);

    Device lost_metadata(8192);
    lost_metadata.boot();
    lost_metadata.gps();
    feed(lost_metadata, 4000, 0, 1);
    Snapshot before = snapshot(WIND_SPEED, HOUR);
    int64_t old_clock = lost_metadata.clock;
    for (size_t pos = 0; pos < lost_metadata.memory.size(); pos += 8)
        if (lost_metadata.memory[pos + 6] >= 240 && lost_metadata.memory[pos + 6] < 248)
            lost_metadata.memory[pos + 2] ^= 1;
    lost_metadata.boot(false, 10);
    CHECK(finite_count(snapshot(WIND_SPEED, HOUR)) == 0);
    lost_metadata.gps();
    compare_recovered(before, snapshot(WIND_SPEED, HOUR), -old_clock - 10,
                      lost_metadata.clock, HOUR, 0.0051f);
}

void run_long_stream(bool gps_known)
{
    Device d;
    d.boot();
    if (gps_known) d.gps();
    int days = full ? 400 : 2;
    for (int day = 0; day < days; ++day) {
        // Every second for five types, including time either side of midnight.
        feed(d, DAY_SECONDS, day % 5);
        if (day % 7 == 0 || day + 1 == days) {
            std::array<Snapshot, 5> before;
            for (int bin = HOUR; bin <= YEAR; ++bin) before[bin] = snapshot(WIND_SPEED, bin);
            int64_t old_clock = d.clock;
            bool retained = !gps_known || day % 2 == 0;
            d.boot(retained, 37);
            if (gps_known) d.gps();
            for (int bin = HOUR; bin <= YEAR; ++bin)
                compare_recovered(before[bin], snapshot(WIND_SPEED, bin),
                                  retained ? 0 : -old_clock - 37, d.clock, bin, 0.0051f);
        }
        if (full && day % 50 == 49) {
            std::printf("  %s: simulated %d days, EEPROM writes=%llu\n",
                        gps_known ? "dated" : "relative", day + 1,
                        static_cast<unsigned long long>(d.writes));
            std::fflush(stdout);
        }
    }
    for (int bin = HOUR; bin <= YEAR; ++bin) {
        Snapshot s = snapshot(WIND_SPEED, bin);
        CHECK(finite_count(s) > 0);
        CHECK(finite_count(s) <= 82);
        valid_series(d, WIND_SPEED, bin);
    }
    if (full) CHECK(finite_count(snapshot(WIND_SPEED, YEAR)) >= 75);
    auto stats = history_get_statistics();
    uint64_t forced = 0;
    for (int bin = HOUR; bin <= YEAR; ++bin) forced += stats.forced_evictions[bin];
    // A cold boot must commit its new clock identity before GPS arrives. If
    // the medium is full, this can sacrifice a few deferred dated records.
    CHECK(forced == stats.deferred_evictions);
    CHECK(stats.max_search_nodes <= 120);
    CHECK(stats.storage_available);
    CHECK(*std::min_element(d.wear.begin(), d.wear.end()) > 0);
    if (!gps_known) {
        // The very first GPS fix arrives after a year of relative logging,
        // including two wraps of the second-resolution bins.
        d.gps();
        uint64_t writes = d.writes;
        for (int i = 0; i < 100; ++i) { d.advance(1); d.gps(); }
        CHECK(d.writes == writes);
        Snapshot before = snapshot(WIND_SPEED, YEAR);
        int64_t old_clock = d.clock;
        d.boot(false, 31);
        d.gps();
        compare_recovered(before, snapshot(WIND_SPEED, YEAR), -old_clock - 31,
                          d.clock, YEAR, 0.0051f);
    }
}

void test_long_running() { run_long_stream(true); run_long_stream(false); }

} // namespace

int main(int argc, char **argv)
{
    std::string filter;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--quick")) full = false;
        else if (!std::strcmp(argv[i], "--full")) full = true;
        else if (!std::strcmp(argv[i], "--filter") && i + 1 < argc) filter = argv[++i];
        else { std::fprintf(stderr, "usage: %s [--quick|--full] [--filter text]\n", argv[0]); return 2; }
    }
    const std::pair<const char *, std::function<void()>> tests[] = {
        {"eight reset/GPS/retained-clock combinations", test_reset_matrix},
        {"sampling, extrema, pressure, gaps, JSON, expiry", test_sampling_and_json},
        {"web snapshots, independent extrema, circular means", test_web_snapshots_and_angles},
        {"calendar validation and GPS corrections", test_calendar_and_clock_corrections},
        {"timestamp wraps and long deep sleeps", test_wraps_and_sleep},
        {"capacity, eviction priority, indexed lookup, configuration", test_capacity_eviction_and_configuration},
        {"absent EEPROM and unrepresentable input", test_absent_storage_and_bad_values},
        {"nineteen measurement types", test_many_types},
        {"interrupted sample writes", test_sample_write_interruptions},
        {"interrupted anchors and checkpoints", test_metadata_write_interruptions},
        {"recycled generation tags across 600 resets", test_generation_reuse},
        {"interrupted generation recycling never revives stale samples", test_interrupted_generation_reuse},
        {"dated anchors survive many cold boots", test_multiple_anchors},
        {"input outages, bounded gap records, and write-cycle geometry", test_gaps_idle_and_eeprom_wear},
        {"absolute timestamp wrap and delayed GPS recovery", test_absolute_wrap_and_deferred_recovery},
        {"random reset sequences checked against an independent clock oracle", test_random_resets_against_clock_oracle},
        {"CRC corruption and legacy-format rejection", test_corruption_and_legacy},
        {"every-second multi-sensor stream over days/months/year", test_long_running}
    };
    unsigned passed = 0, failed = 0;
    auto start = std::chrono::steady_clock::now();
    for (const auto &test : tests) {
        if (!filter.empty() && std::string(test.first).find(filter) == std::string::npos) continue;
        uint64_t before = checks;
        auto begin = std::chrono::steady_clock::now();
        std::printf("RUN %s\n", test.first);
        std::fflush(stdout);
        try {
            test.second();
            ++passed;
            double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
            std::printf("PASS %s (%llu checks, %.2fs)\n", test.first,
                        static_cast<unsigned long long>(checks - before), elapsed);
        } catch (const std::exception &error) {
            ++failed;
            std::fprintf(stderr, "FAIL %s: %s\n", test.first, error.what());
        }
        std::fflush(stdout);
    }
    double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::printf("%u passed, %u failed; %llu checks; %.2fs\n", passed, failed,
                static_cast<unsigned long long>(checks), elapsed);
    return failed || !passed ? 1 : 0;
}
