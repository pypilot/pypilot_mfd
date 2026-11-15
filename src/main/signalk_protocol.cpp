/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include "signalk_protocol.h"
#include "settings.h"
#include "display.h"
#include "history.h"
#include "rapidjson/document.h"
#include "rapidjson/stringbuffer.h"
#include "rapidjson/writer.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>

namespace {
constexpr double degrees = 180.0 / 3.14159265358979323846;
constexpr double knots = 1.0 / .5144444444444444;
struct Mapping { const char *path; display_item_e item; double scale, offset; };
const Mapping mappings[] = {
    {"environment.wind.speedApparent", WIND_SPEED, knots, 0},
    {"environment.wind.angleApparent", WIND_ANGLE, degrees, 0},
    {"environment.wind.speedTrue", TRUE_WIND_SPEED, knots, 0},
    {"environment.wind.angleTrue", TRUE_WIND_ANGLE, degrees, 0},
    {"navigation.speedOverGround", GPS_SPEED, knots, 0},
    {"navigation.courseOverGroundTrue", GPS_HEADING, degrees, 0},
    {"navigation.headingMagnetic", COMPASS_HEADING, degrees, 0},
    // The MFD and pypilot currently use degrees/second for rate of turn.
    {"navigation.rateOfTurn", RATE_OF_TURN, degrees, 0},
    {"navigation.speedThroughWater", WATER_SPEED, knots, 0},
    {"steering.rudderAngle", RUDDER_ANGLE, degrees, 0},
    {"environment.outside.temperature", AIR_TEMPERATURE, 1, -273.15},
    {"environment.outside.pressure", BAROMETRIC_PRESSURE, 1e-5, 0},
    {"environment.outside.relativeHumidity", RELATIVE_HUMIDITY, 100, 0},
    {"environment.water.temperature", WATER_TEMPERATURE, 1, -273.15},
    {"environment.depth.belowSurface", DEPTH, 1, 0},
    {"steering.autopilot.target.headingTrue", ROUTE_INFO, degrees, 0},
    {"navigation.attitude", PITCH, 1, 0},
    {"navigation.position", LATITUDE, 1, 0},
};
constexpr size_t count = sizeof mappings / sizeof *mappings;
static_assert(DISPLAY_COUNT <= 32, "Increase SignalKDecoder timestamp capacity");
bool number(const rapidjson::Value &v, const char *key, double &value)
{
    if(!v.IsObject() || !v.HasMember(key) || !v[key].IsNumber()) return false;
    value = v[key].GetDouble();
    return std::isfinite(value);
}
void update_clock(double stamp)
{
#ifdef CONFIG_IDF_TARGET_ESP32S3
    if(!display_data_accepts(TIME, SIGNALK_DATA)) return;
    time_t seconds = static_cast<time_t>(stamp);
    tm utc{};
    if(!gmtime_r(&seconds, &utc)) return;
    uint32_t date = utc.tm_mday * 10000 + (utc.tm_mon + 1) * 100 + (utc.tm_year + 1900) % 100;
    float second = utc.tm_sec + stamp - seconds;
    history_set_time(date, utc.tm_hour, utc.tm_min, second);
    display_data_update(TIME, utc.tm_hour * 3600 + utc.tm_min * 60 + second, SIGNALK_DATA);
#endif
}
void emit(display_item_e item, double value)
{
    if(std::isfinite(value)) display_data_update(item, value, SIGNALK_DATA);
}
}

// RFC3339, including fractional seconds and numeric timezone offsets. Civil
// date arithmetic avoids depending on the ESP's unset wall clock/timezone.
bool signalk_timestamp(const char *text, double &seconds)
{
    int y, m, d, h, minute, second, n = 0;
    if(sscanf(text, "%4d-%2d-%2dT%2d:%2d:%2d%n", &y, &m, &d, &h, &minute, &second, &n) != 6 ||
       y < 1970 || m < 1 || m > 12 || d < 1 || h < 0 || h > 23 || minute < 0 || minute > 59 || second < 0 || second > 60)
        return false;
    const int days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    bool leap = y % 4 == 0 && (y % 100 != 0 || y % 400 == 0);
    if(d > days[m-1] + (m == 2 && leap)) return false;
    const char *p = text + n;
    double fraction = 0, place = .1;
    if(*p == '.') {
        ++p;
        if(*p < '0' || *p > '9') return false;
        while(*p >= '0' && *p <= '9') { fraction += (*p++ - '0') * place; place *= .1; }
    }
    int offset = 0;
    if(*p == 'Z') ++p;
    else if(*p == '+' || *p == '-') {
        int oh, om, used = 0, sign = *p++ == '+' ? 1 : -1;
        if(sscanf(p, "%2d:%2d%n", &oh, &om, &used) != 2 || used != 5 || oh < 0 || oh > 23 || om < 0 || om > 59)
            return false;
        offset = sign * (oh * 3600 + om * 60);
        p += used;
    } else return false;
    if(*p) return false;
    y -= m <= 2;
    int era = y / 400, yo = y - era * 400;
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int64_t day = era * 146097LL + yo * 365 + yo/4 - yo/100 + doy - 719468;
    seconds = day * 86400.0 + h*3600 + minute*60 + second + fraction - offset;
    return true;
}

void SignalKDecoder::reset()
{
    self.clear(); server_time = 0; hello_time = 0; timestamps.fill(0);
}

bool SignalKDecoder::parse(const std::string &message, int64_t now_us)
{
    rapidjson::Document doc;
    if(doc.Parse(message.data(), message.size()).HasParseError() || !doc.IsObject()) return false;
    if(doc.HasMember("self") && doc["self"].IsString()) {
        double clock;
        if(!doc.HasMember("timestamp") || !doc["timestamp"].IsString() ||
           !signalk_timestamp(doc["timestamp"].GetString(), clock)) return false;
        self = doc["self"].GetString();
        server_time = clock; hello_time = now_us;
        timestamps[TIME] = clock;
        update_clock(clock);
        return true;
    }
    if(!server_time || !doc.HasMember("context") || !doc["context"].IsString()) return false;
    std::string context = doc["context"].GetString();
    if(context != self && context != "vessels.self") return false;
    if(!doc.HasMember("updates") || !doc["updates"].IsArray()) return false;
    double now = server_time + (now_us - hello_time) * 1e-6;
    for(const auto &update : doc["updates"].GetArray()) {
        if(!update.IsObject() || !update.HasMember("timestamp") || !update["timestamp"].IsString() ||
           !update.HasMember("values") || !update["values"].IsArray()) continue;
        double stamp;
        if(!signalk_timestamp(update["timestamp"].GetString(), stamp) || stamp > now + 5) continue;
        if(stamp >= timestamps[TIME] + 1 && now - stamp <= 5) {
            update_clock(stamp); timestamps[TIME] = stamp;
        }
        for(const auto &entry : update["values"].GetArray()) {
            if(!entry.IsObject() || !entry.HasMember("path") || !entry["path"].IsString() || !entry.HasMember("value")) continue;
            for(size_t i = 0; i < count; ++i) {
                const auto &m = mappings[i];
                if(strcmp(entry["path"].GetString(), m.path)) continue;
                double max_age = m.item == AIR_TEMPERATURE || m.item == BAROMETRIC_PRESSURE || m.item == RELATIVE_HUMIDITY ? 30 : 5;
                if(now - stamp > max_age) break;
                const auto &v = entry["value"];
                // Invalid/null values must not hide a valid update with this timestamp.
                if(m.item == PITCH) {
                    double pitch, roll;
                    if(stamp > timestamps[PITCH] && number(v, "pitch", pitch)) {
                        emit(PITCH, pitch * degrees); timestamps[PITCH] = stamp;
                    }
                    if(stamp > timestamps[HEEL] && number(v, "roll", roll)) {
                        emit(HEEL, roll * degrees); timestamps[HEEL] = stamp;
                    }
                } else if(m.item == LATITUDE) {
                    double lat, lon;
                    if(stamp > timestamps[LATITUDE] && number(v, "latitude", lat) && number(v, "longitude", lon) &&
                       std::abs(lat) <= 90 && std::abs(lon) <= 180) {
                        emit(LATITUDE, lat); emit(LONGITUDE, lon); timestamps[m.item] = stamp;
                    }
                } else if(stamp > timestamps[m.item] && v.IsNumber() && std::isfinite(v.GetDouble())) {
                    double value = v.GetDouble() * m.scale + m.offset;
                    if(m.item == ROUTE_INFO) {
#ifdef CONFIG_IDF_TARGET_ESP32S3
                        if(display_data_accepts(ROUTE_INFO, SIGNALK_DATA)) {
                            route_info.target_bearing = value;
                            emit(ROUTE_INFO, 0);
                        }
#endif
                    } else emit(m.item, value);
                    timestamps[m.item] = stamp;
                }
                break;
            }
        }
    }
    return true;
}

std::string signalk_subscription()
{
    rapidjson::StringBuffer buf;
    rapidjson::Writer<rapidjson::StringBuffer> w(buf);
    w.StartObject(); w.Key("context"); w.String("vessels.self"); w.Key("subscribe"); w.StartArray();
    for(const auto &m : mappings) {
        w.StartObject(); w.Key("path"); w.String(m.path);
        w.Key("minPeriod"); w.Int(500); w.Key("format"); w.String("delta");
        w.Key("policy"); w.String("instant"); w.EndObject();
    }
    w.EndArray(); w.EndObject();
    return buf.GetString();
}

std::string signalk_websocket_endpoint(const std::string &discovery)
{
    rapidjson::Document doc;
    if(doc.Parse(discovery.c_str()).HasParseError() || !doc.IsObject() ||
       !doc.HasMember("endpoints") || !doc["endpoints"].IsObject()) return "";
    auto &e = doc["endpoints"];
    if(!e.HasMember("v1") || !e["v1"].IsObject() || !e["v1"].HasMember("signalk-ws") || !e["v1"]["signalk-ws"].IsString()) return "";
    std::string url = e["v1"]["signalk-ws"].GetString();
    if(url.compare(0, 5, "ws://") && url.compare(0, 6, "wss://")) return "";
    return url + (url.find('?') == std::string::npos ? "?" : "&") + "subscribe=none";
}
