/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#include "web_dashboard.h"
#include "web_dashboard_ais.h"
#include "web_color_schemes.h"
#include "dashboard_layout.h"
#include "settings.h"
#include "display.h"
#include "display_fields.h"
#include "hardware.h"
#include "history.h"
#include <esp_timer.h>
#include <rapidjson/writer.h>
#include <rapidjson/stringbuffer.h>
#include <algorithm>
#include <cmath>
#include <ctime>
#include <map>
#include <mutex>
#include <set>
#include "whitespace_tokenizer.h"
#include <atomic>

namespace
{
using Writer = rapidjson::Writer<rapidjson::StringBuffer>;
std::mutex mutex;
std::string layout, epoch;
uint64_t config_revision = 1;
unsigned storage_revision = 0;
uint64_t selection_revision = 0;
std::string selection_source, selection_json = "[]";
std::set<std::string> page_ids;
std::map<std::string,std::string> builtin_pages;

void cache_pages(const rapidjson::Value &config)
{
    page_ids.clear(); builtin_pages.clear();
    for (const auto &page : config["pages"].GetArray()) {
        const std::string id=page["id"].GetString();
        page_ids.insert(id);
        auto builtin=dashboard_builtin_page(page);
        if (!builtin.empty()) builtin_pages[id]=builtin;
    }
}

void refresh_layout()
{
    if (storage_revision == dashboard_layout_revision()) return;
    layout = dashboard_load_layout(&storage_revision);
    rapidjson::Document config;
    config.Parse<rapidjson::kParseIterativeFlag>(layout.c_str());
    cache_pages(config);
    ++config_revision;
}

void refresh_selection()
{
    static uint32_t previous_generation;
    const auto generation = settings_dashboard_selection_generation();
    if (generation == previous_generation) return;
    const auto disabled=settings_dashboard_disabled();
    previous_generation = generation;
    if (selection_revision && disabled==selection_source) return;
    selection_source=disabled; ++selection_revision;
    rapidjson::StringBuffer b; Writer w(b);
    w.StartArray();
    whitespace_tokenizer words(disabled);
    for (std::string id; words.next(id);) w.String(id.c_str());
    w.EndArray(); selection_json=b.GetString();
}

void write_selection(Writer &w)
{
    w.StartObject();
    w.Key("revision"); w.Uint64(selection_revision);
    w.Key("disabled"); w.RawValue(selection_json.c_str(),selection_json.size(),rapidjson::kArrayType);
    w.EndObject();
}
struct Series {
    history_snapshot snapshot;
    uint64_t revision = 0;
    std::string delta;
};
struct Reading {
    double value = 0;
    bool numeric = false, field = false;
    std::string source, text, units;
};
constexpr int full_precision = -1, speed_precision = -2;
constexpr double decimal_scales[] = {1,10,100,1000,10000,100000,1000000,10000000,100000000};
struct ValueSubscription {
    const dashboard_measurement *measurement = nullptr;
    int digits = full_precision;
    bool sent = false;
    Reading last;

    bool changed(const Reading &next) const {
        if (!sent || last.source != next.source || last.numeric != next.numeric ||
            last.text != next.text || last.units != next.units) return true;
        if (!next.numeric) return false;
        const double a = last.value, b = next.value;
        // Direction arrows and signed zero can change even when the text rounds to zero.
        if (std::signbit(a) != std::signbit(b) || (a == 0) != (b == 0)) return true;
        if (a == b) return false;
        int places = digits;
        if (places == full_precision) return true;
        if (places == speed_precision) {
            if ((a < 10) != (b < 10)) return true;
            places = b < 10 ? 1 : 0;
        }
        const double scale = decimal_scales[places];
        return std::nearbyint(a * scale) != std::nearbyint(b * scale);
    }
};
struct Client {
    std::map<std::string, ValueSubscription> values;
    std::map<std::string, uint64_t> histories;
    uint64_t config = 0;
    uint64_t selection = 0;
    dashboard_ais_client ais;
};
std::map<std::string, Series> series;
std::map<uint64_t, Client> clients;
const char *ranges[] = {"5m", "1h", "1d", "1m", "1y"};
int range_index(const std::string &range)
{
    for (int i = 0; i < 5; i++)
        if (range == ranges[i])
            return i;
    return -1;
}
std::string error_json(const std::string &error)
{
    rapidjson::StringBuffer b;
    Writer w(b);
    w.StartObject();
    w.Key("error");
    w.String(error.c_str());
    w.EndObject();
    return b.GetString();
}
void number(Writer &w, double v)
{
    if (std::isfinite(v))
        w.Double(v);
    else
        w.Null();
}
bool equal(float a, float b) { return a == b || (std::isnan(a) && std::isnan(b)); }
bool equal(const history_sample &a, const history_sample &b)
{
    return a.time == b.time && a.sequence == b.sequence && equal(a.value, b.value);
}
void point(Writer &w, const history_sample &p, double scale)
{
    w.StartArray();
    w.Int64(p.time);
    number(w, p.value * scale);
    w.Uint64(p.sequence);
    w.EndArray();
}
bool key_parts(const std::string &key, const dashboard_measurement *&m, int &range)
{
    auto slash = key.find('/');
    if (slash == std::string::npos)
        return false;
    m = dashboard_measurement_find(key.substr(0, slash));
    range = range_index(key.substr(slash + 1));
    return m && m->history && range >= 0;
}
Series &refresh(const std::string &key)
{
    auto &s = series[key];
    const dashboard_measurement *m = nullptr;
    int range = 0;
    key_parts(key, m, range);
    auto next =
        history_get_snapshot(static_cast<display_item_e>(m->item), static_cast<history_range_e>(range));
    bool same = s.revision && equal(s.snapshot.high, next.high) && equal(s.snapshot.low, next.low) &&
                s.snapshot.points.size() == next.points.size() &&
                std::equal(next.points.begin(), next.points.end(), s.snapshot.points.begin(),
                           [](const auto &a, const auto &b) { return equal(a, b); });
    if (same) {
        s.snapshot.now = next.now;
        return s;
    }
    size_t drop = 0, overlap = 0;
    // Only prefix expiry + suffix append can be applied as a delta. A clock
    // correction, eviction within the series or restore requests a fresh GET.
    if (!next.points.empty()) {
        while (drop < s.snapshot.points.size() && !equal(s.snapshot.points[drop], next.points[0]))
            ++drop;
        while (drop + overlap < s.snapshot.points.size() && overlap < next.points.size() &&
               equal(s.snapshot.points[drop + overlap], next.points[overlap]))
            ++overlap;
    } else
        drop = s.snapshot.points.size();
    bool reset = drop + overlap != s.snapshot.points.size();
    rapidjson::StringBuffer b;
    Writer w(b);
    w.SetMaxDecimalPlaces(5);
    w.StartObject();
    w.Key("key");
    w.String(key.c_str());
    w.Key("base");
    w.Uint64(s.revision);
    w.Key("revision");
    w.Uint64(++s.revision);
    w.Key("now");
    w.Int64(next.now);
    if (reset) {
        w.Key("reset");
        w.Bool(true);
    } else {
        if (drop) {
            w.Key("drop");
            w.Uint64(drop);
        }
        if (overlap < next.points.size()) {
            w.Key("append");
            w.StartArray();
            for (size_t i = overlap; i < next.points.size(); ++i)
                point(w, next.points[i], m->scale);
            w.EndArray();
        }
        if (!equal(s.snapshot.high, next.high)) {
            w.Key("high");
            number(w, next.high * m->scale);
        }
        if (!equal(s.snapshot.low, next.low)) {
            w.Key("low");
            number(w, next.low * m->scale);
        }
    }
    w.EndObject();
    s.delta = b.GetString();
    s.snapshot = std::move(next);
    return s;
}
void collect_unused()
{
    for (auto it = series.begin(); it != series.end();) {
        bool used = false;
        for (const auto &c : clients)
            if (c.second.histories.count(it->first)) {
                used = true;
                break;
            }
        if (!used)
            it = series.erase(it);
        else
            ++it;
    }
}
std::string snapshot_json(const std::string &key, Series &s)
{
    const dashboard_measurement *m = nullptr;
    int range = 0;
    key_parts(key, m, range);
    rapidjson::StringBuffer b;
    Writer w(b);
    w.SetMaxDecimalPlaces(5);
    w.StartObject();
    w.Key("epoch");
    w.String(epoch.c_str());
    w.Key("key");
    w.String(key.c_str());
    w.Key("revision");
    w.Uint64(s.revision);
    w.Key("now");
    w.Int64(s.snapshot.now);
    w.Key("duration");
    w.Int64(s.snapshot.duration);
    w.Key("data");
    w.StartArray();
    for (const auto &p : s.snapshot.points)
        point(w, p, m->scale);
    w.EndArray();
    w.Key("high");
    number(w, s.snapshot.high * m->scale);
    w.Key("low");
    number(w, s.snapshot.low * m->scale);
    w.EndObject();
    return b.GetString();
}
Reading read_value(const dashboard_measurement &m, int64_t now)
{
    Reading reading;
    float value = 0;
    std::string source;
    uint64_t time = 0;
    bool valid = display_data_get(static_cast<display_item_e>(m.item), value, source, time);
    // Staleness must not depend on the LCD being on (its poll owns data_timeout).
    int64_t timeout = (m.item == BAROMETRIC_PRESSURE || m.item == AIR_TEMPERATURE ||
                       m.item == RELATIVE_HUMIDITY || m.item == AIR_QUALITY || m.item == BATTERY_VOLTAGE)
                          ? 30000000
                          : (m.item == ROUTE_INFO || m.item == PYPILOT) ? 10000000 : 5000000;
    valid = valid && now - static_cast<int64_t>(time) < timeout;
    reading.field = m.item == ROUTE_INFO || m.item == PYPILOT || m.item == TIME ||
                       m.item == LATITUDE || m.item == LONGITUDE;
    if (reading.field) {
        if (valid) valid = display_field_value(m.id, value, reading.text, &reading.units);
        else reading.text = "---";
    }
    if (valid) {
        reading.source = std::move(source);
        reading.numeric = std::isfinite(value);
        if (reading.numeric) reading.value = double(value) * m.scale;
    }
    return reading;
}

void write_value(Writer &w, const Reading &reading)
{
    w.StartObject();
    // Each update replaces the whole reading. An omitted numeric value also
    // clears an old reading and avoids value:null on textual pypilot fields.
    if (reading.numeric) { w.Key("value"); w.Double(reading.value); }
    w.Key("source");
    w.String(reading.source.c_str());
    if (reading.field) { w.Key("text"); w.String(reading.text.c_str()); }
    if (!reading.units.empty()) { w.Key("units"); w.String(reading.units.c_str()); }
    w.EndObject();
}
} // namespace
void web_dashboard_setup()
{
    std::lock_guard<std::mutex> guard(mutex);
    if (!layout.empty())
        return;
    layout = dashboard_load_layout(&storage_revision);
    rapidjson::Document config;
    config.Parse<rapidjson::kParseIterativeFlag>(layout.c_str());
    cache_pages(config);
    epoch = std::to_string(std::time(nullptr)) + "-" + std::to_string(esp_timer_get_time());
}
dashboard_response web_dashboard_get(const std::string &uri)
{
    std::lock_guard<std::mutex> guard(mutex);
    if (uri == "/api/dashboard" || uri.rfind("/api/dashboard?", 0) == 0) {
        refresh_layout();
        refresh_selection();
        rapidjson::StringBuffer b;
        Writer w(b);
        w.StartObject();
        w.Key("revision");
        w.Uint64(config_revision);
        w.Key("epoch");
        w.String(epoch.c_str());
        w.Key("pypilot_service"); w.Bool(pypilot_service_mode);
        w.Key("config");
        w.RawValue(layout.c_str(), layout.size(), rapidjson::kObjectType);
        w.Key("page_selection"); write_selection(w);
        w.Key("builtin_pages"); w.StartObject();
        for (const auto &page : builtin_pages) { w.Key(page.first.c_str()); w.String(page.second.c_str()); }
        w.EndObject();
        w.Key("display"); w.StartObject();
        w.Key("rgb"); w.Bool(hardware_is_rgb());
        w.Key("use_360"); w.Bool(settings.use_360);
        w.Key("use_fahrenheit"); w.Bool(settings.use_fahrenheit);
        w.Key("use_depth_ft"); w.Bool(settings.use_depth_ft);
        w.Key("use_inHg"); w.Bool(settings.use_inHg);
        w.Key("lat_lon_format"); w.String(std::string(settings.lat_lon_format).c_str());
        w.EndObject();
        w.Key("limits"); w.StartObject();
        w.Key("pages"); w.Uint(dashboard_max_pages); w.Key("bytes"); w.Uint(dashboard_max_bytes);
        w.EndObject();
        w.Key("measurements");
        w.StartArray();
        for (size_t i = 0; i < dashboard_measurement_count; ++i) {
            const auto &m = dashboard_measurements[i];
            w.StartObject();
            w.Key("id");
            w.String(m.id);
            w.Key("label");
            w.String(m.label);
            w.Key("native_label");
            const auto *pypilot = display_pypilot_field(m.id);
            w.String(pypilot ? pypilot->label : m.item == ROUTE_INFO ? m.label :
                     display_get_item_label(display_item_e(m.item)).c_str());
            w.Key("native_scale"); w.Double(m.scale);
            w.Key("units");
            w.String(m.units);
            w.Key("decimals");
            w.Int(m.decimals);
            w.Key("circular");
            w.Bool(m.circular);
            w.Key("history");
            w.Bool(m.history);
            w.Key("types"); w.StartArray();
            for (const char *type : {"numeric","stats","history","wind","heel","gauge","ais","route","pypilot","gps_wind"})
                if (dashboard_widget_allowed(type,m)) w.String(type);
            w.EndArray();
            w.EndObject();
        }
        w.EndArray();
        w.EndObject();
        return {200, b.GetString()};
    }
    if (uri.rfind("/api/history?", 0) == 0) {
        std::string item, range;
        size_t start = uri.find('?') + 1;
        while (start < uri.size()) {
            auto end = uri.find('&', start);
            auto pair = uri.substr(start, end - start);
            auto eq = pair.find('=');
            if (eq != std::string::npos) {
                if (pair.substr(0, eq) == "item")
                    item = pair.substr(eq + 1);
                if (pair.substr(0, eq) == "range")
                    range = pair.substr(eq + 1);
            }
            if (end == std::string::npos)
                break;
            start = end + 1;
        }
        std::string key = item + "/" + range;
        const dashboard_measurement *m = nullptr;
        int r = 0;
        if (!key_parts(key, m, r))
            return {400, error_json("Unknown history measurement or range")};
        if (!series.count(key) && series.size() >= 24)
            return {429, error_json("Too many active histories")};
        auto &s = refresh(key);
        auto out = snapshot_json(key, s);
        collect_unused();
        return {200, out};
    }
    return {404, error_json("Not found")};
}
std::string web_dashboard_open(uint64_t client)
{
    std::lock_guard<std::mutex> guard(mutex);
    if (clients.size() >= 4 && !clients.count(client))
        return error_json("Too many dashboard clients");
    clients[client] = Client{};
    clients[client].config = config_revision;
    return "{\"hello\":1,\"epoch\":\"" + epoch + "\"}";
}
void web_dashboard_close(uint64_t client)
{
    std::lock_guard<std::mutex> guard(mutex);
    clients.erase(client);
    collect_unused();
}
std::string web_dashboard_receive(uint64_t client, const std::string &message)
{
    std::lock_guard<std::mutex> guard(mutex);
    auto it = clients.find(client);
    if (it == clients.end())
        return error_json("Dashboard connection unavailable");
    rapidjson::Document d;
    if (message.size() > dashboard_max_bytes ||
        d.Parse<rapidjson::kParseIterativeFlag | rapidjson::kParseValidateEncodingFlag>(message.data(),
                                                                                        message.size())
            .HasParseError() ||
        !d.IsObject() || !d.HasMember("op") || !d["op"].IsString())
        return error_json("Invalid dashboard message");
    std::string op = d["op"].GetString();
    if (op == "ping") return "{\"pong\":true}";
    refresh_layout();
    if(op=="color_schemes")return web_color_schemes_receive(message);
    if (op == "set_enabled" || op == "auto_enable") {
        if (!d.HasMember("epoch") || !d["epoch"].IsString() || d["epoch"].GetString()!=epoch)
            return error_json("MFD restarted. Reload the dashboard before changing pages.");
        if (op=="set_enabled") {
            if (!d.HasMember("id") || !d["id"].IsString() || !page_ids.count(d["id"].GetString()) ||
                !d.HasMember("enabled") || !d["enabled"].IsBool())
                return error_json("Expected a saved page ID and enabled boolean");
            settings_dashboard_enable(d["id"].GetString(),d["enabled"].GetBool());
            settings_store();
        } else display_auto();
        refresh_selection();
        rapidjson::StringBuffer b; Writer w(b);
        w.StartObject(); w.Key("selection_saved"); w.Bool(true);
        w.Key("page_selection"); write_selection(w); w.EndObject();
        return b.GetString();
    }
    if (op == "subscribe") {
        if (!d.HasMember("values") || !d["values"].IsArray() || d["values"].Size() > 32 ||
            !d.HasMember("histories") || !d["histories"].IsArray() || d["histories"].Size() > 24)
            return error_json("Invalid subscription");
        std::map<std::string, ValueSubscription> values;
        std::set<std::string> histories;
        for (const auto &v : d["values"].GetArray()) {
            const auto *m = v.IsString() ? dashboard_measurement_find(v.GetString()) : nullptr;
            if (!m) return error_json("Unknown measurement");
            values[m->id].measurement = m;
        }
        if (d.HasMember("precision")) {
            if (!d["precision"].IsObject() || d["precision"].MemberCount() > values.size())
                return error_json("Invalid subscription precision");
            for (const auto &p : d["precision"].GetObject()) {
                auto v = values.find(p.name.GetString());
                if (v == values.end()) return error_json("Precision requires a subscribed value");
                if (p.value.IsUint() && p.value.GetUint() < sizeof(decimal_scales)/sizeof(*decimal_scales))
                    v->second.digits = p.value.GetUint();
                else if (p.value.IsString() && std::string(p.value.GetString()) == "speed" &&
                         (v->second.measurement->item == GPS_SPEED || v->second.measurement->item == WIND_SPEED ||
                          v->second.measurement->item == TRUE_WIND_SPEED || v->second.measurement->item == WATER_SPEED))
                    v->second.digits = speed_precision;
                else return error_json("Invalid subscription precision");
            }
        }
        for (const auto &h : d["histories"].GetArray()) {
            const dashboard_measurement *m = nullptr;
            int r = 0;
            if (!h.IsString() || !key_parts(h.GetString(), m, r))
                return error_json("Unknown history");
            histories.insert(h.GetString());
        }
        std::set<std::string> all = histories;
        for (const auto &c : clients)
            if (c.first != client)
                for (const auto &h : c.second.histories)
                    all.insert(h.first);
        if (all.size() > 24)
            return error_json("Too many active histories");
        auto &c = it->second;
        c.values = std::move(values);
        c.ais = dashboard_ais_client{};
        c.histories.clear();
        collect_unused();
        for (const auto &key : histories)
            c.histories[key] = refresh(key).revision;
        return "{\"subscribed\":true}";
    }
    if (op == "save") {
        if (!d.HasMember("epoch") || !d["epoch"].IsString() || d["epoch"].GetString() != epoch)
            return error_json("MFD restarted. Reload the dashboard before saving.");
        if (!d.HasMember("revision") || !d["revision"].IsUint64() ||
            d["revision"].GetUint64() != config_revision)
            return error_json("Dashboard changed in another browser. Reload before saving.");
        std::string error;
        if (!d.HasMember("config") || !dashboard_store_layout(d["config"], d.GetAllocator(), error, storage_revision, &storage_revision))
            return error_json(error.empty() ? "Missing configuration" : error);
        rapidjson::StringBuffer b;
        Writer w(b);
        d["config"].Accept(w);
        layout = b.GetString();
        cache_pages(d["config"]);
        ++config_revision;
        it->second.config = config_revision;
        return "{\"saved\":true,\"revision\":" + std::to_string(config_revision) + "}";
    }
    return error_json("Unknown dashboard operation");
}
std::vector<dashboard_message> web_dashboard_poll()
{
    std::lock_guard<std::mutex> guard(mutex);
    std::vector<dashboard_message> output;
    if (clients.empty()) return output;
    static int64_t last = 0;
    int64_t now = esp_timer_get_time();
    if (now - last < 200000)
        return output;
    last = now;
    refresh_layout();
    refresh_selection();
    for (auto &s : series)
        refresh(s.first);
    std::map<const dashboard_measurement *, Reading> readings;
    dashboard_ais_snapshot ais;
    bool have_ais = false;
    for (auto &entry : clients) {
        auto &c = entry.second;
        rapidjson::StringBuffer b;
        Writer w(b);
        w.SetMaxDecimalPlaces(8);
        bool changed = false;
        w.StartObject();
        w.Key("values");
        w.StartObject();
        for (auto &[id, sub] : c.values) {
            if (id == "ais") continue;
            auto [it, inserted] = readings.try_emplace(sub.measurement);
            if (inserted) it->second = read_value(*sub.measurement, now);
            if (!sub.changed(it->second)) continue;
            sub.sent = true;
            sub.last = it->second;
            changed = true;
            w.Key(id.c_str());
            write_value(w, sub.last);
        }
        w.EndObject();
        w.Key("histories");
        w.StartArray();
        for (auto &h : c.histories) {
            auto &s = series[h.first];
            if (h.second == s.revision)
                continue;
            changed = true;
            if (h.second + 1 == s.revision)
                w.RawValue(s.delta.c_str(), s.delta.size(), rapidjson::kObjectType);
            else {
                w.StartObject();
                w.Key("key");
                w.String(h.first.c_str());
                w.Key("reset");
                w.Bool(true);
                w.EndObject();
            }
            h.second = s.revision;
        }
        w.EndArray();
        if (c.values.count("ais") && (c.ais.reset || now - c.ais.last_poll >= 1000000)) {
            c.ais.last_poll = now;
            if (!have_ais) { ais = dashboard_ais_collect(now); have_ais = true; }
            auto update = dashboard_ais_update(c.ais, ais);
            if (!update.empty()) {
                changed = true; w.Key("ais");
                w.RawValue(update.c_str(), update.size(), rapidjson::kObjectType);
            }
        }
        if (c.config != config_revision) {
            changed = true;
            c.config = config_revision;
            w.Key("config_changed");
            w.Uint64(config_revision);
        }
        if (c.selection != selection_revision) {
            changed = true; c.selection=selection_revision;
            w.Key("page_selection"); write_selection(w);
        }
        w.EndObject();
        if (changed)
            output.push_back({entry.first, b.GetString()});
    }
    return output;
}

#ifndef __linux__
#include <esp_log.h>
namespace
{
httpd_handle_t dashboard_server;
esp_err_t dashboard_http(httpd_req_t *req)
{
    auto response = web_dashboard_get(req->uri);
    if (response.status == 400)
        httpd_resp_set_status(req, "400 Bad Request");
    if (response.status == 429)
        httpd_resp_set_status(req, "429 Too Many Requests");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, response.body.data(), response.body.size());
}
esp_err_t dashboard_ws(httpd_req_t *req)
{
    int fd = httpd_req_to_sockfd(req);
    std::string response;
    if (req->method == HTTP_GET)
        response = web_dashboard_open(fd);
    else {
        httpd_ws_frame_t frame = {};
        esp_err_t err = httpd_ws_recv_frame(req, &frame, 0);
        if (err != ESP_OK)
            return err;
        if (frame.type == HTTPD_WS_TYPE_CLOSE) {
            web_dashboard_close(fd);
            return ESP_OK;
        }
        if (frame.type != HTTPD_WS_TYPE_TEXT || frame.len > dashboard_max_bytes || !frame.final) {
            web_dashboard_close(fd);
            httpd_sess_trigger_close(dashboard_server, fd);
            return ESP_FAIL;
        }
        std::string message(frame.len, '\0');
        frame.payload = reinterpret_cast<uint8_t *>(message.data());
        err = httpd_ws_recv_frame(req, &frame, frame.len);
        if (err != ESP_OK)
            return err;
        response = web_dashboard_receive(fd, message);
    }
    httpd_ws_frame_t out = {};
    out.type = HTTPD_WS_TYPE_TEXT;
    out.final = true;
    out.payload = reinterpret_cast<uint8_t *>(response.data());
    out.len = response.size();
    return httpd_ws_send_frame(req, &out);
}
} // namespace
void web_dashboard_register(httpd_handle_t server)
{
    dashboard_server = server;
    web_dashboard_setup();
    httpd_uri_t api = {};
    api.uri = "/api/dashboard";
    api.method = HTTP_GET;
    api.handler = dashboard_http;
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &api));
    api.uri = "/api/history";
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &api));
    api.uri = "/ws_dashboard";
    api.handler = dashboard_ws;
    api.is_websocket = true;
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &api));
}
void web_dashboard_esp_poll()
{
    if (!dashboard_server)
        return;
    // Serialize replies and live frames on the HTTP task, with at most one
    // pending batch. Never interleave a frame header with another writer.
    static std::atomic<bool> pending{false};
    if (pending.exchange(true))
        return;
    auto messages = web_dashboard_poll();
    if (messages.empty()) {
        pending = false;
        return;
    }
    auto *batch = new std::vector<dashboard_message>(std::move(messages));
    auto send = [](void *arg) {
        auto *batch = static_cast<std::vector<dashboard_message> *>(arg);
        for (auto &message : *batch) {
            int fd = static_cast<int>(message.client);
            if (httpd_ws_get_fd_info(dashboard_server, fd) != HTTPD_WS_CLIENT_WEBSOCKET) {
                web_dashboard_close(fd);
                continue;
            }
            httpd_ws_frame_t frame = {};
            frame.type = HTTPD_WS_TYPE_TEXT;
            frame.final = true;
            frame.payload = reinterpret_cast<uint8_t *>(message.body.data());
            frame.len = message.body.size();
            if (httpd_ws_send_frame_async(dashboard_server, fd, &frame) != ESP_OK)
                web_dashboard_close(fd);
        }
        delete batch;
        pending = false;
    };
    if (httpd_queue_work(dashboard_server, send, batch) != ESP_OK) {
        delete batch;
        pending = false;
    }
}
#endif
