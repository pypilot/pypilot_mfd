/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include <cassert>
#include <Wire.h>
#include <esp_psram.h>
#include "extio.h"
#include "hardware.h"

MockWire Wire;
size_t mock_psram;
int64_t mock_time = 10000000;
unsigned error_count;
std::vector<std::pair<int, int>> gpio_writes;

bool MockWire::begin(int sda, int scl, int frequency)
{
    assert(sda == 40 && scl == 41 && frequency == 100000);
    started = true;
    return true;
}
void MockWire::beginTransmission(uint8_t address)
{
    assert(started && address == 0x24);
    pending.clear();
}
int MockWire::endTransmission()
{
    if (!present) return 2;
    writes.push_back(pending);
    if (fail_next) { fail_next = false; return 2; }
    return 0;
}

int main()
{
    mock_psram = 8 * 1024 * 1024;
    Wire.present = false;
    extio_setup();
    assert(error_count == 1);
    assert(!extio_set(EXTIO_LED));
    assert(!extio_clr(EXTIO_LED));
    assert(gpio_writes.empty()); // Missing RGB expander must never fall back to GPIO.

    Wire.present = true;
    extio_setup();
    assert((Wire.writes[1] == std::vector<uint8_t>{0x02, 0}));
    assert((Wire.writes[2] == std::vector<uint8_t>{0x06, 0}));
    assert(extio_set(EXTIO_LED));
    assert((Wire.writes.back() == std::vector<uint8_t>{0x02, 1}));
    assert(extio_set(EXTIO_BL | EXTIO_ENA_NMEA0));
    assert((Wire.writes.back() == std::vector<uint8_t>{0x02, 0x45}));
    const auto count = Wire.writes.size();
    assert(extio_set(EXTIO_LED) && Wire.writes.size() == count);
    Wire.fail_next = true;
    mock_time += 10000000;
    assert(!extio_clr(EXTIO_LED));
    assert(error_count == 2);
    assert(extio_clr(EXTIO_LED)); // Retry even though the preceding write requested the same value.
    assert(Wire.writes.size() == count + 2);
    assert((Wire.writes.back() == std::vector<uint8_t>{0x02, 0x44}));
    assert(gpio_writes.empty());

    mock_psram = 2 * 1024 * 1024;
    Wire = MockWire{};
    extio_setup();
    gpio_writes.clear();
    assert(extio_set(EXTIO_LED));
    assert((gpio_writes == std::vector<std::pair<int,int>>{{11, 1}}));
    assert(extio_set(EXTIO_ENA_NMEA));
    assert((gpio_writes.back() == std::pair<int,int>{14, 1}));
    assert(extio_clr(EXTIO_LED));
    assert((gpio_writes.back() == std::pair<int,int>{11, 0}));
    assert(Wire.writes.empty());
}
