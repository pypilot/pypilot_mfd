/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#pragma once
#include <array>
#include <cstdint>
#include <string>

// Protocol decoding is shared; transports deliver complete WebSocket messages
// on the application's thread. No display/history updates in a network worker.
class SignalKDecoder {
public:
    void reset();
    bool parse(const std::string &message, int64_t now_us);
private:
    std::string self;
    double server_time = 0;
    int64_t hello_time = 0;
    std::array<double, 32> timestamps{};
};
std::string signalk_subscription();
std::string signalk_websocket_endpoint(const std::string &discovery);
bool signalk_timestamp(const char *text, double &seconds);
