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
#include <limits>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include "rapidjson/document.h"

static void output_and_access()
{
    auto pending = signalk_access_reply(R"({"state":"PENDING","href":"/signalk/v1/access/requests/123"})");
    assert(pending.state == SignalKAccessReply::pending && pending.href == "/signalk/v1/access/requests/123");
    pending = signalk_access_reply(R"({"state":"PENDING","href":"/signalk/v1/requests/123"})");
    assert(pending.state == SignalKAccessReply::pending && pending.href == "/signalk/v1/requests/123");
    assert(signalk_access_reply(R"({"state":"PENDING","href":"http://other/token"})").href.empty());
    assert(signalk_access_reply(R"({"state":"PENDING","href":"/signalk/v1/requests/../token"})").href.empty());
    auto approved = signalk_access_reply(R"({"state":"COMPLETED","accessRequest":{"permission":"APPROVED","token":"test-token"}})");
    assert(approved.state == SignalKAccessReply::approved && approved.token == "test-token");
    assert(signalk_access_reply(R"({"accessRequest":{"permission":"DENIED"}})").state == SignalKAccessReply::denied);
    assert(signalk_access_reply(R"({"accessRequest":{"permission":"APPROVED"}})").state == SignalKAccessReply::failed);
    assert(signalk_access_reply("[]").state == SignalKAccessReply::failed);
    const std::string id = signalk_client_uuid();
    assert(id.size() == 36 && id[14] == '4' && id[8] == '-' && id != signalk_client_uuid());
    rapidjson::Document request;
    request.Parse(signalk_access_request(id).c_str());
    assert(request["clientId"].GetString() == id);
    assert(std::string(request["permissions"].GetString()) == "readwrite");
    assert(std::string(request["description"].GetString()) == "pypilot_mfd");

    SignalKOutput output;
    output.instrument(WIND_SPEED, 10, 100);
    output.instrument(WIND_ANGLE, 270, 100);
    output.instrument(AIR_TEMPERATURE, 20, 100);
    output.instrument(BAROMETRIC_PRESSURE, 1.01325, 100);
    output.instrument(LATITUDE, 0, 100);
    output.instrument(LONGITUDE, 0, 100);
    output.instrument(HEEL, 90, 100);
    output.instrument(LEEWAY_ANGLE, -5, 100);
    output.put("bad", std::numeric_limits<float>::quiet_NaN(), 100);
    rapidjson::Document delta;
    delta.Parse(output.take("pypilot_mfd", 200).c_str());
    assert(std::string(delta["context"].GetString()) == "vessels.self");
    assert(std::string(delta["updates"][0]["$source"].GetString()) == "pypilot_mfd");
    std::map<std::string, const rapidjson::Value *> values;
    for(auto &entry : delta["updates"][0]["values"].GetArray()) values[entry["path"].GetString()] = &entry["value"];
    assert(values.size() == 7 && !values.count("bad"));
    assert(std::abs(values.at("navigation.leewayAngle")->GetDouble() + 5*M_PI/180) < .00001);
    assert(std::abs(values.at("environment.wind.speedApparent")->GetDouble() - 5.14444444) < .00001);
    assert(std::abs(values.at("environment.wind.angleApparent")->GetDouble() + M_PI/2) < .00001);
    assert(std::abs(values.at("environment.outside.temperature")->GetDouble() - 293.15) < .0001);
    assert(std::abs(values.at("environment.outside.pressure")->GetDouble() - 101325) < .1);
    assert((*values.at("navigation.position"))["latitude"].GetDouble() == 0);
    assert((*values.at("navigation.position"))["longitude"].GetDouble() == 0);
    assert(std::abs((*values.at("navigation.attitude"))["roll"].GetDouble() - M_PI/2) < .00001);
    assert(output.take("test", 300).empty());
    output.instrument(LATITUDE, 1, 400);
    assert(output.take("test", 500).empty());
    output.instrument(LONGITUDE, 2, 600);
    assert(!output.take("test", 700).empty());
    output.instrument(WIND_SPEED, 10, 100);
    assert(output.take("test", 5000101).empty());

    char directory[] = "/tmp/mfd-signalk-token-test.XXXXXX";
    assert(mkdtemp(directory));
    int cwd = open(".", O_RDONLY);
    assert(cwd >= 0 && chdir(directory) == 0);
    assert(signalk_load_token().empty());
    assert(signalk_store_token("test-token") && signalk_load_token() == "test-token");
    struct stat st{};
    assert(stat("signalk-token", &st) == 0 && (st.st_mode & 0777) == 0600);
    assert(signalk_store_token("replacement") && signalk_load_token() == "replacement");
    assert(signalk_store_token("") && signalk_load_token().empty());
    assert(fchdir(cwd) == 0); close(cwd); rmdir(directory);
}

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
    output_and_access();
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
    delta(value("navigation.rateOfTurn", "-0.05235987756"));
    assert(std::abs(values.at(RATE_OF_TURN) + 3) < .0001);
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
    delta(value("navigation.headingTrue", "1.9792033717615696"));
    assert(std::abs(values[TRUE_HEADING]-113.4f)<.0001f);
    delta(value("navigation.headingTrue", "null"), "2026-11-15T12:00:01Z", "vessels.boat", 2000000);
    assert(std::abs(values[TRUE_HEADING]-113.4f)<.0001f);
    delta(value("navigation.headingTrue", "0"), "2026-11-15T12:00:01Z", "vessels.boat", 2000000);
    assert(values[TRUE_HEADING]==0);
    delta(value("navigation.leewayAngle", "-0.1"));
    assert(std::abs(values[LEEWAY_ANGLE] + 5.729578) < .0001);
    delta(value("navigation.leewayAngle", "null"), "2026-11-15T12:00:01Z", "vessels.boat", 2000000);
    assert(std::abs(values[LEEWAY_ANGLE] + 5.729578) < .0001);
    delta(value("navigation.leewayAngle", "0"), "2026-11-15T12:00:01Z", "vessels.boat", 2000000);
    assert(values[LEEWAY_ANGLE] == 0);
    delta(value("navigation.leewayAngle", "0.1"), "2026-11-15T12:00:02Z", "vessels.boat", 3000000);
    assert(std::abs(values[LEEWAY_ANGLE] - 5.729578) < .0001);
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
    assert(values[TRUE_HEADING]==0); // Magnetic headings never replace true heading.
    route_allowed = false; route_info.target_bearing = 123; route_info.brg = 160;
    delta(value("steering.autopilot.target.headingTrue", "2"));
    assert(route_info.target_bearing == 123 && route_info.brg == 160);
    route_allowed = true;
    delta(value("steering.autopilot.target.headingTrue", "2"), "2026-11-15T12:00:01Z", "vessels.boat", 2000000);
    assert(std::abs(route_info.target_bearing - 114.59156) < .0001);
    assert(std::isnan(route_info.brg));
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
    assert(signalk_subscription().find("navigation.leewayAngle") != std::string::npos);
    assert(signalk_subscription().find("navigation.headingTrue") != std::string::npos);
    puts("Signal K parser: units, zero coordinates, malformed input, timestamps, contexts and routes passed");
}
