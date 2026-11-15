/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#pragma once
#include <cstdint>
#include <utility>
#include <vector>
#define LOW 0
#define OUTPUT 1
using gpio_num_t = int;
extern int64_t mock_time;
extern std::vector<std::pair<int, int>> gpio_writes;
inline int64_t esp_timer_get_time() { return mock_time; }
inline void digitalWrite(int pin, int value) { gpio_writes.emplace_back(pin, value); }
inline void pinMode(int, int) {}
inline void gpio_hold_en(int) {}
inline void gpio_hold_dis(int) {}
inline int analogRead(int) { return 0; }
struct MockWire {
    bool started = false, present = true, fail_next = false;
    std::vector<uint8_t> pending;
    std::vector<std::vector<uint8_t>> writes;
    bool begin(int sda, int scl, int frequency);
    void beginTransmission(uint8_t address);
    void write(uint8_t value) { pending.push_back(value); }
    int endTransmission();
    int requestFrom(uint8_t, uint8_t) { return 1; }
    int read() { return 0; }
};
extern MockWire Wire;
