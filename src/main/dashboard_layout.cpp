/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#include "dashboard_layout.h"
#include "settings.h"
#include "display.h"
#include "ais.h"
#include "display_fields.h"
#include <cstdio>
#include <cstring>
#include <set>
#include <vector>
#include <unistd.h>
#include <atomic>
#include <mutex>

const dashboard_measurement dashboard_measurements[] = {
    {"wind_speed", "Apparent Wind Speed", "kn", WIND_SPEED, 1, 1, false, true},
    {"wind_angle", "Apparent Wind Angle", "°", WIND_ANGLE, 0, 1, true, true},
    {"true_wind_speed", "True Wind Speed", "kn", TRUE_WIND_SPEED, 1, 1, false, true},
    {"true_wind_angle", "True Wind Angle", "°", TRUE_WIND_ANGLE, 0, 1, true, true},
    {"gps_speed", "Speed Over Ground", "kn", GPS_SPEED, 1, 1, false, true},
    {"gps_heading", "Course Over Ground", "°", GPS_HEADING, 0, 1, true, true},
    {"latitude", "Latitude", "°", LATITUDE, 5, 1, false, false},
    {"longitude", "Longitude", "°", LONGITUDE, 5, 1, false, false},
    {"pressure", "Barometric Pressure", "hPa", BAROMETRIC_PRESSURE, 1, 1000, false, true},
    {"air_temperature", "Air Temperature", "°C", AIR_TEMPERATURE, 1, 1, false, true},
    {"humidity", "Relative Humidity", "%", RELATIVE_HUMIDITY, 1, 1, false, true},
    {"air_quality", "Air Quality", "", AIR_QUALITY, 0, 1, false, true},
    {"battery_voltage", "Battery Voltage", "V", BATTERY_VOLTAGE, 2, 1, false, true},
    {"water_speed", "Speed Through Water", "kn", WATER_SPEED, 1, 1, false, true},
    {"water_temperature", "Water Temperature", "°C", WATER_TEMPERATURE, 1, 1, false, true},
    {"depth", "Depth", "m", DEPTH, 1, 1, false, true},
    {"heading", "Compass Heading", "°", COMPASS_HEADING, 0, 1, true, true},
    {"pitch", "Pitch", "°", PITCH, 1, 1, false, true},
    {"heel", "Heel", "°", HEEL, 1, 1, false, true},
    {"rate_of_turn", "Rate of Turn", "°/s", RATE_OF_TURN, 1, 1, false, true},
    {"rudder", "Rudder Angle", "°", RUDDER_ANGLE, 1, 1, false, true},
    {"ais", "AIS targets", "", AIS_DATA, 0, 1, false, false},
    {"time", "Time", "", TIME, 3, 1, false, false},
    {"route_course", "Route Course", "°", ROUTE_INFO, 1, 1, true, false},
    {"route_xte", "XTE", "nmi", ROUTE_INFO, 1, 1, false, false},
    {"route_bearing", "BRG", "°", ROUTE_INFO, 0, 1, true, false},
    {"route_vmg", "VMG", "kn", ROUTE_INFO, 0, 1, false, false},
    {"route_range", "RNG", "nmi", ROUTE_INFO, 2, 1, false, false},
    {"route_ttg", "TTG", "", ROUTE_INFO, 0, 1, false, false},
    {"pypilot_heading", "pypilot Heading", "°", PYPILOT, 0, 1, true, false},
    {"pypilot_command", "pypilot Command", "°", PYPILOT, 0, 1, true, false},
    {"pypilot_mode", "pypilot Mode", "", PYPILOT, 0, 1, false, false},
    {"pypilot_profile", "pypilot Profile", "", PYPILOT, 0, 1, false, false},
    {"pypilot_runtime", "pypilot Runtime", "", PYPILOT, 1, 1, false, false},
    {"pypilot_watts", "pypilot Power", "W", PYPILOT, 1, 1, false, false},
    {"pypilot_amp_hours", "pypilot Amp Hours", "Ah", PYPILOT, 1, 1, false, false},
    {"pypilot_rudder", "pypilot Rudder", "°", PYPILOT, 1, 1, false, false},
    {"pypilot_voltage", "pypilot Voltage", "V", PYPILOT, 1, 1, false, false},
    {"pypilot_motor_temp", "pypilot Motor Temperature", "°C", PYPILOT, 1, 1, false, false},
    {"pypilot_controller_temp", "pypilot Controller Temperature", "°C", PYPILOT, 1, 1, false, false}};
const size_t dashboard_measurement_count =
    sizeof(dashboard_measurements) / sizeof(*dashboard_measurements);
const dashboard_measurement *dashboard_measurement_find(const std::string &id)
{
    for (const auto &m : dashboard_measurements)
        if (id == m.id)
            return &m;
    return nullptr;
}

bool dashboard_widget_allowed(const std::string &type, const dashboard_measurement &m)
{
    if (m.item == AIS_DATA) return type == "ais";
    if (m.item == PYPILOT) return type == "pypilot";
    if (m.item == TIME) return type == "numeric";
    if (m.item == ROUTE_INFO) return type == "numeric" || (type == "route" && std::string(m.id) == "route_course");
    if (type == "gps_wind") return m.item == GPS_HEADING;
    if (type == "wind") return m.item == WIND_ANGLE || m.item == TRUE_WIND_ANGLE;
    if (type == "heel") return m.item == HEEL;
    if (type == "history" || type == "stats") return m.history;
    return type == "numeric" || type == "gauge";
}

std::string dashboard_default_layout()
{
    return R"json({"version":1,"pages":[
      {"id":"sailing","name":"Sailing","widgets":{
        "wind":{"type":"wind","item":"wind_angle","fill":true},
        "speed":{"type":"numeric","item":"gps_speed","fill":true},
        "depth":{"type":"numeric","item":"depth","fill":true},
        "heel":{"type":"heel","item":"heel","fill":true},
        "trend":{"type":"history","item":"wind_speed","range":"5m","orientation":"horizontal","fill":true}},
       "layouts":{
        "portrait":{"rows":3,"cols":1,"cells":["wind",{"rows":1,"cols":3,"cells":["speed","depth","heel"]},"trend"]},
        "square":{"rows":2,"cols":1,"cells":[{"rows":1,"cols":2,"cells":["wind",{"rows":3,"cols":1,"cells":["speed","depth","heel"]}]},"trend"]},
        "landscape":{"rows":1,"cols":3,"cells":["wind",{"rows":3,"cols":1,"cells":["speed","depth","heel"]},"trend"]}}},
      {"id":"wind","name":"Wind Trends","widgets":{
        "aws":{"type":"numeric","item":"wind_speed","fill":false},
        "tws":{"type":"numeric","item":"true_wind_speed","fill":false},
        "speed":{"type":"history","item":"wind_speed","range":"5m","orientation":"vertical","fill":true},
        "angle":{"type":"history","item":"wind_angle","range":"5m","orientation":"vertical","fill":true}},
       "layouts":{
        "portrait":{"rows":2,"cols":2,"cells":["aws","tws","speed","angle"]},
        "square":{"rows":2,"cols":2,"cells":["aws","tws","speed","angle"]},
        "landscape":{"rows":1,"cols":2,"cells":[{"rows":2,"cols":1,"cells":["aws","speed"]},{"rows":2,"cols":1,"cells":["tws","angle"]}]}}},
      {"id":"weather","name":"Weather","widgets":{
        "pressure":{"type":"history","item":"pressure","range":"1d","orientation":"horizontal","fill":true},
        "temperature":{"type":"numeric","item":"air_temperature","fill":true},
        "humidity":{"type":"numeric","item":"humidity","fill":true},
        "voltage":{"type":"numeric","item":"battery_voltage","fill":true}},
       "layouts":{
        "portrait":{"rows":2,"cols":1,"cells":["pressure",{"rows":3,"cols":1,"cells":["temperature","humidity","voltage"]}]},
        "square":{"rows":2,"cols":1,"cells":["pressure",{"rows":1,"cols":3,"cells":["temperature","humidity","voltage"]}]},
        "landscape":{"rows":1,"cols":2,"cells":["pressure",{"rows":3,"cols":1,"cells":["temperature","humidity","voltage"]}]}}}
    ]})json";
}
namespace
{
std::mutex storage_mutex;
std::atomic<unsigned> layout_revision{1};
#ifdef __linux__
const char *filename = "dashboard.json";
#else
const char *filename = "/storage/dashboard.json";
#endif
bool identifier(const rapidjson::Value &v)
{
    if (!v.IsString() || !v.GetStringLength() || v.GetStringLength() > 40)
        return false;
    for (unsigned i = 0; i < v.GetStringLength(); ++i) {
        char c = v.GetString()[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
              c == '-'))
            return false;
    }
    return true;
}
bool dimensions(const rapidjson::Value &v)
{
    if (v.HasMember("fill") && !v["fill"].IsBool()) return false;
    for (const char *key : {"width", "height"})
        if (v.HasMember(key) && (!v[key].IsNumber() || v[key].GetDouble() <= 0 ||
                                 v[key].GetDouble() > 1)) return false;
    return true;
}
bool grid(const rapidjson::Value &v, const rapidjson::Value &widgets, std::set<std::string> &used,
          int depth, int &nodes)
{
    if (++nodes > 192 || depth > 6 || !v.IsObject() || !dimensions(v))
        return false;
    for (const char *k : {"rows", "cols"})
        if (!v.HasMember(k) || !v[k].IsInt() || v[k].GetInt() < 1 || v[k].GetInt() > 12)
            return false;
    int count = v["rows"].GetInt() * v["cols"].GetInt();
    if (count > 64 || !v.HasMember("cells") || !v["cells"].IsArray() || int(v["cells"].Size()) != count)
        return false;
    for (const auto &cell : v["cells"].GetArray()) {
        if (cell.IsNull())
            continue;
        if (cell.IsString() || (cell.IsObject() && cell.HasMember("widget"))) {
            if (cell.IsObject() && (cell.HasMember("cells") || !dimensions(cell))) return false;
            const auto &id = cell.IsString() ? cell : cell["widget"];
            if (!id.IsString() || !widgets.HasMember(id.GetString()) || !used.insert(id.GetString()).second)
                return false;
        } else if (!grid(cell, widgets, used, depth + 1, nodes))
            return false;
    }
    return true;
}
} // namespace
bool dashboard_validate_layout(const rapidjson::Value &c, std::string &error)
{
    error = "Invalid dashboard: expected version 1, 1–32 pages, valid widgets and bounded grids";
    // Bound unknown extension fields too, before the JSON writer or browser
    // recursively walks them. Parse iteratively so malformed input cannot use
    // the firmware task's small stack just by nesting JSON arrays.
    std::vector<std::pair<const rapidjson::Value *, unsigned>> pending{{&c, 0}};
    unsigned visited = 0;
    while (!pending.empty()) {
        auto entry = pending.back();
        pending.pop_back();
        if (entry.second > 20 || ++visited > 8192)
            return false;
        const auto &v = *entry.first;
        if (v.IsObject())
            for (const auto &m : v.GetObject())
                pending.push_back({&m.value, entry.second + 1});
        if (v.IsArray())
            for (const auto &a : v.GetArray())
                pending.push_back({&a, entry.second + 1});
    }

    if (!c.IsObject() || !c.HasMember("version") || !c["version"].IsInt() ||
        c["version"].GetInt() != 1 || !c.HasMember("pages") || !c["pages"].IsArray() ||
        c["pages"].Empty() || c["pages"].Size() > dashboard_max_pages)
        return false;
    std::set<std::string> ids;
    for (const auto &p : c["pages"].GetArray()) {
        if (!p.IsObject() || !p.HasMember("id") || !identifier(p["id"]) ||
            !ids.insert(p["id"].GetString()).second || !p.HasMember("name") || !p["name"].IsString() ||
            !p["name"].GetStringLength() || p["name"].GetStringLength() > 80 ||
            !p.HasMember("widgets") || !p["widgets"].IsObject() || p["widgets"].MemberCount() > 32 ||
            !p.HasMember("layouts") || !p["layouts"].IsObject())
            return false;
        for (const auto &w : p["widgets"].GetObject()) {
            const auto &v = w.value;
            if (!identifier(w.name) || !v.IsObject() || !v.HasMember("type") || !v["type"].IsString() ||
                !v.HasMember("item") || !v["item"].IsString())
                return false;
            std::string type = v["type"].GetString();
            const auto *m = dashboard_measurement_find(v["item"].GetString());
            if (!m || !dashboard_widget_allowed(type,*m)) return false;
            if (type == "ais" && (!v.HasMember("range_nm") || !v["range_nm"].IsNumber() ||
                                  ais_range_index(v["range_nm"].GetFloat()) < 0)) return false;
            if (!dimensions(v))
                return false;
            if (v.HasMember("label") && (!v["label"].IsString() || v["label"].GetStringLength() > 80))
                return false;
            if (type == "history" || type == "stats") {
                if (!m->history || !v.HasMember("range") || !v["range"].IsString())
                    return false;
                std::string range = v["range"].GetString();
                if (range != "5m" && range != "1h" && range != "1d" && range != "1m" && range != "1y")
                    return false;
            }
            if (v.HasMember("orientation") &&
                (!v["orientation"].IsString() ||
                 (std::strcmp(v["orientation"].GetString(), "horizontal") &&
                  std::strcmp(v["orientation"].GetString(), "vertical"))))
                return false;
        }
        bool any = false;
        for (const char *aspect : {"portrait", "square", "landscape"}) {
            if (!p["layouts"].HasMember(aspect))
                continue;
            any = true;
            int nodes = 0;
            std::set<std::string> used;
            if (!grid(p["layouts"][aspect], p["widgets"], used, 0, nodes))
                return false;
        }
        if (!any)
            return false;
    }
    error.clear();
    return true;
}
unsigned dashboard_layout_revision() { return layout_revision.load(); }

std::string dashboard_load_layout(unsigned *revision)
{
    std::lock_guard<std::mutex> guard(storage_mutex);
    if (revision) *revision = layout_revision.load();
    FILE *f = std::fopen(filename, "rb");
    if (f) {
        std::string json;
        char buf[2048];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, f)) && json.size() + n <= dashboard_max_bytes)
            json.append(buf, n);
        bool ok = std::feof(f) && !std::ferror(f);
        std::fclose(f);
        rapidjson::Document d;
        std::string error;
        if (ok &&
            !d.Parse<rapidjson::kParseIterativeFlag | rapidjson::kParseValidateEncodingFlag>(
                  json.c_str())
                 .HasParseError() &&
            dashboard_validate_layout(d, error))
            return json;
    }
    return dashboard_default_layout();
}
bool dashboard_store_layout(const std::string &json, std::string &error)
{
    std::lock_guard<std::mutex> guard(storage_mutex);
    const std::string temp = std::string(filename) + ".tmp";
    FILE *f = std::fopen(temp.c_str(), "wb");
    if (!f) {
        error = "Could not open dashboard storage";
        return false;
    }
    bool ok = std::fwrite(json.data(), 1, json.size(), f) == json.size();
    if (std::fflush(f))
        ok = false;
    // LittleFS commits on close; Linux also flushes to disk before atomic rename.
#ifdef __linux__
    if (ok && fsync(fileno(f)))
        ok = false;
#endif
    if (std::fclose(f))
        ok = false;
    if (ok && !std::rename(temp.c_str(), filename)) {
        ++layout_revision;
        return true;
    }
    std::remove(temp.c_str());
    error = "Could not save dashboard";
    return false;
}
