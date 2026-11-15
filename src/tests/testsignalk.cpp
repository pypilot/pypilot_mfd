/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include "settings.h"
#include "display.h"
#include "signalk_protocol.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <map>

static std::map<display_item_e, float> values;
static int samples;
static bool route_allowed = true;
route_info_t route_info;
void display_data_update(display_item_e item, float value, data_source_e source)
{
    assert(source == SIGNALK_DATA);
    values[item] = value;
    if(item != TIME) ++samples;
}
bool display_data_accepts(display_item_e item, data_source_e) { return item != ROUTE_INFO || route_allowed; }
static unsigned clock_date;
void history_set_time(uint32_t date, int, int, float) { clock_date = date; }

int main()
{
    double stamp, offset;
    assert(signalk_timestamp("2026-11-15T12:00:00.125Z", stamp));
    assert(signalk_timestamp("2026-11-15T05:00:00.125-07:00", offset));
    assert(stamp == offset && stamp == 1794744000.125);
    assert(!signalk_timestamp("2026-02-29T00:00:00Z", stamp));
    assert(!signalk_timestamp("2026-11-15T12:00:00", stamp));
    assert(!signalk_timestamp("2026-11-15T12:00:00Zjunk", stamp));
    SignalKDecoder decoder;
    assert(decoder.parse(R"({"self":"vessels.boat","timestamp":"2026-11-15T12:00:00Z"})", 1000000));
    assert(clock_date == 151126);
    auto delta = [&](std::string entries, const char *time="2026-11-15T12:00:00Z", const char *context="vessels.boat", int64_t now=1000000) {
        return decoder.parse(std::string("{\"context\":\"") + context + "\",\"updates\":[{\"timestamp\":\"" + time + "\",\"values\":[" + entries + "]}]}", now);
    };
    auto value = [](const char *path, const char *v) { return std::string("{\"path\":\"") + path + "\",\"value\":" + v + "}"; };
    assert(delta(value("navigation.position", R"({"latitude":0,"longitude":0})")));
    assert(values[LATITUDE] == 0 && values[LONGITUDE] == 0);
    delta(value("navigation.attitude", R"({"pitch":0.1,"roll":-0.2,"yaw":null})"));
    assert(std::abs(values[PITCH] - 5.729578) < .0001);
    assert(std::abs(values[HEEL] + 11.459156) < .0001);
    delta(value("navigation.speedOverGround", "0.5144444444444444"));
    assert(std::abs(values[GPS_SPEED] - 1) < .0001);
    delta(value("environment.wind.speedTrue", "5.144444444444444"));
    assert(std::abs(values[TRUE_WIND_SPEED] - 10) < .0001);
    delta(value("environment.outside.pressure", "101325"));
    assert(std::abs(values[BAROMETRIC_PRESSURE] - 1.01325) < .00001);
    delta(value("environment.outside.temperature", "293.15"));
    assert(std::abs(values[AIR_TEMPERATURE] - 20) < .0001);
    delta(value("environment.outside.relativeHumidity", "0.65"));
    assert(values[RELATIVE_HUMIDITY] == 65);
    int before = samples;
    delta(value("navigation.speedOverGround", "99")); // duplicate timestamp
    delta(value("navigation.headingMagnetic", "1"), "2026-11-15T11:59:50Z"); // stale cache
    delta(value("navigation.headingMagnetic", "1"), "2026-11-15T12:00:10Z"); // future
    delta(value("navigation.headingMagnetic", "1"), "2026-11-15T12:00:00Z", "vessels.other");
    delta(value("navigation.position", R"({"latitude":91,"longitude":0})"), "2026-11-15T12:00:01Z");
    delta(value("navigation.headingMagnetic", "null"));
    delta("null,{},17");
    assert(!decoder.parse("{broken", 1000000));
    assert(!decoder.parse("[]", 1000000));
    assert(samples == before);
    delta(value("navigation.headingMagnetic", "1")); // invalid/null did not consume timestamp
    assert(samples == before + 1);
    route_allowed = false; route_info.target_bearing = 123;
    delta(value("steering.autopilot.target.headingTrue", "2"));
    assert(route_info.target_bearing == 123);
    route_allowed = true;
    delta(value("steering.autopilot.target.headingTrue", "2"), "2026-11-15T12:00:01Z", "vessels.boat", 2000000);
    assert(std::abs(route_info.target_bearing - 114.59156) < .0001);
    delta(value("navigation.attitude", R"({"pitch":0.3})"), "2026-11-15T12:00:02Z", "vessels.boat", 3000000);
    delta(value("navigation.attitude", R"({"roll":0.4})"), "2026-11-15T12:00:02Z", "vessels.boat", 3000000);
    assert(std::abs(values[PITCH] - 17.188734) < .0001);
    assert(std::abs(values[HEEL] - 22.918312) < .0001);
    decoder.reset();
    before = samples;
    delta(value("navigation.headingMagnetic", "2"));
    assert(samples == before); // wait for a new server hello on reconnect
    assert(signalk_websocket_endpoint("{}").empty());
    assert(signalk_websocket_endpoint(R"({"endpoints":{"v1":{"signalk-ws":"ws://localhost:3000/signalk/v1/stream"}}})") == "ws://localhost:3000/signalk/v1/stream?subscribe=none");
    assert(signalk_subscription().find("navigation.position") != std::string::npos);
    puts("Signal K parser: units, zero coordinates, malformed input, timestamps, contexts and routes passed");
}
