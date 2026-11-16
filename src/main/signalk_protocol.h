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
#include <map>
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

std::string signalk_client_uuid();
std::string signalk_load_token();
bool signalk_store_token(const std::string &token);
std::string signalk_access_request(const std::string &client_id);
struct SignalKAccessReply {
    enum State { failed, pending, approved, denied } state = failed;
    std::string href, token;
};
SignalKAccessReply signalk_access_reply(const std::string &json);

// Coalesce fresh output by path. Position/attitude components are serialized
// as objects, and expired samples are never replayed after access approval.
class SignalKOutput {
public:
    void put(const std::string &path, float value, int64_t now);
    void instrument(int item, float value, int64_t now);
    std::string take(const std::string &source, int64_t now);
    void clear() { values.clear(); }
private:
    struct Value { float value; int64_t time; };
    std::map<std::string, Value> values;
};
