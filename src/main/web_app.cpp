/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@proton.me>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include "web_app.h"
#include <cmath>
#include <cstring>
#include <esp_timer.h>
#include "settings.h"
#include "display.h"
#include "sensors.h"
#include "serial.h"
#include "utils.h"
#include "zeroconf.h"
#ifdef CONFIG_IDF_TARGET_ESP32S3
#include "signalk.h"
#include "hardware.h"
#include "usb_host_serial.h"
#include "rs422_serial.h"
#include "web_data.h"
#else
#include <data.h>
#endif
#include <rapidjson/document.h>
#include <rapidjson/prettywriter.h>
#include <rapidjson/stringbuffer.h>

using PrettyWriter = rapidjson::PrettyWriter<rapidjson::StringBuffer>;
void settings_read(rapidjson::Document &s);
const char *settings_obsolete_alarm(const rapidjson::Value &s);
rapidjson::StringBuffer settings_json(bool include_inactive=false);
void sensors_write_transmitters(PrettyWriter &writer, bool info);

std::string web_current_json()
{
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);

    writer.SetMaxDecimalPlaces(2);
    writer.StartObject(); {
        writer.Key("wind");
        writer.StartObject(); {
            writer.Key("direction");
            float dir = lpwind_dir;
            if(std::isnan(dir) || std::isinf(dir))
                writer.Null();
            else
                writer.Double(dir);
            writer.Key("knots");
            writer.Double(wind_knots);

            writer.Key("accel");
            writer.StartObject(); {
                writer.Key("x");
                if (std::isfinite(accel_x)) writer.Double(accel_x); else writer.Null();
                writer.Key("y");
                if (std::isfinite(accel_y)) writer.Double(accel_y); else writer.Null();
                writer.Key("z");
                if (std::isfinite(accel_z)) writer.Double(accel_z); else writer.Null();
            }
            writer.EndObject();
        }
        writer.EndObject();
    }
    writer.EndObject();

    return buffer.GetString();
}

std::string web_display_data_json() {
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);

    writer.SetMaxDecimalPlaces(2);
    float value;
    std::string source;
    uint64_t time, t0 = esp_timer_get_time();
    writer.StartObject();
    for(int i=0; i<DISPLAY_COUNT; i++)
        if(display_data_get((display_item_e)i, value, source, time)) {
            std::string name = display_get_item_label((display_item_e)i);
            writer.Key(name.c_str());
            writer.StartObject(); {
                writer.Key("value");
                writer.Double(value);
                writer.Key("source");
                writer.String(source.c_str());
                writer.Key("latency");
                writer.Uint64((t0 - time) / 1000);
            }
            writer.EndObject();
        }
    writer.EndObject();

    return buffer.GetString();
}

std::string web_settings_json()
{
    rapidjson::StringBuffer s = settings_json();
    rapidjson::Document settings;
    settings.Parse(s.GetString());
    settings.RemoveMember("signalk_token");
    settings.RemoveMember("signalk_access_url");
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
    settings.Accept(writer);
    return buffer.GetString();
}

std::string web_info_json(const std::string &address)
{
    rapidjson::StringBuffer s;
    rapidjson::Writer<rapidjson::StringBuffer> writer(s);
    writer.StartObject();

#define SR(KEY, VALUE) writer.Key(KEY); writer.String(VALUE.c_str());

    SR("version", float_to_str(VERSION, 2));
    SR("pypilot_addr", ((pypilot_service_mode || pypilot_discovered==2) ? settings.pypilot_addr : std::string("not detected")));

#ifdef CONFIG_IDF_TARGET_ESP32S3
    SR("signalk_addr", (signalk_discovered==2 ? (settings.signalk_addr + ":" + int_to_str(settings.signalk_port)) : std::string("not detected")));
#endif
    SR("ip_address", address);
#ifdef CONFIG_IDF_TARGET_ESP32S3
    writer.Key("lcd_rgb");writer.Bool(hardware_is_rgb());
    SR("usb_host_status", usb_host_serial_status());
    SR("rs422_1_status", rs422_serial_status(0));
    SR("rs422_2_status", rs422_serial_status(1));
#endif

#undef SR
    writer.EndObject();

    return s.GetString();
}

std::string web_sensors_json()
{
    rapidjson::StringBuffer buffer;
    PrettyWriter w(buffer);
    w.SetMaxDecimalPlaces(2);
    w.StartObject();
    w.Key("transmitters");
    sensors_write_transmitters(w, true);
#ifdef CONFIG_IDF_TARGET_ESP32S3
    w.Key("signalk_output_status");
    w.String(settings.output_signalk ? signalk_output_status().c_str() : "");
    w.Key("usb_host_status");
    w.String(usb_host_serial_status().c_str());
    w.Key("rs422_1_status"); w.String(rs422_serial_status(0).c_str());
    w.Key("rs422_2_status"); w.String(rs422_serial_status(1).c_str());
#endif
    w.EndObject();
    return buffer.GetString();
}

std::string web_display_pages_html()
{
    std::string pages;
#ifdef CONFIG_IDF_TARGET_ESP32S3
    for(const auto &page : display_get_pages()) {
        const std::string &name = page.name;
        pages += "<span><input type='checkbox' name='" + name + "' id='page" + name + "'";
        if(page.enabled) pages += " checked";
        if(!page.dashboard_id.empty()) pages += " data-dashboard='" + page.dashboard_id + "'";
        auto escape = [](const std::string &s) {
            std::string out;
            for(char c : s) {
                if(c == '&') out += "&amp;";
                else if(c == '<') out += "&lt;";
                else if(c == '>') out += "&gt;";
                else out += c;
            }
            return out;
        };
        pages += "><label for='page" + name + "'><b>" + name + "</b> " + escape(page.description) + "</label></span>\n";
    }
#endif
    return pages;
}

bool web_apply_message(const std::string &message, std::string &error)
{
    rapidjson::Document doc;
    if(message.size() > 16384 || doc.Parse(message.data(), message.size()).HasParseError() || !doc.IsObject()) {
        error = "Expected a JSON settings object";
        return false;
    }
    if (doc.ObjectEmpty()) return true; // Reading current settings must not rewrite flash.
    if(settings_obsolete_alarm(doc)) {
        error="Obsolete alarm settings format; reload the page";
        return false;
    }
    if(doc.HasMember("command") && !doc["command"].IsString()) {
        error = "command must be a string";
        return false;
    }
    if(doc.HasMember("transmitters") && !doc["transmitters"].IsObject()) {
        error = "transmitters must be an object";
        return false;
    }
    if(doc.HasMember("transmitters")) {
        for(const auto &family : doc["transmitters"].GetObject()) {
            if(!family.value.IsObject()) { error = "transmitter groups must be objects"; return false; }
            for(const auto &device : family.value.GetObject()) {
                if(!device.value.IsObject() ||
                   (device.value.HasMember("position") && !device.value["position"].IsString())) {
                    error = "Expected a transmitter settings object with a string position";
                    return false;
                }
            }
        }
    }
#ifdef CONFIG_IDF_TARGET_ESP32S3
    if(hardware_is_rgb())doc.RemoveMember("contrast");
#endif
    if(doc.HasMember("command")) serial_process_line(doc["command"].GetString());
    settings_read(doc);
    settings_store();
    return true;
}

std::string web_error_json(const std::string &message)
{
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
    writer.StartObject(); writer.Key("error"); writer.String(message.c_str()); writer.EndObject();
    return buffer.GetString();
}

WebAsset web_asset(std::string path)
{
    path.resize(path.find('?') == std::string::npos ? path.size() : path.find('?'));
#ifdef CONFIG_IDF_TARGET_ESP32S3
    if(path == "/") path = pypilot_service_mode ? "/dashboard.html" : "/index.html";
    if(path == "/mfd.html") path = "/display.html"; // Existing bookmarks.
    if (pypilot_service_mode) {
        if (path=="/index.html") path="/pypilot-service.html";
        else if (path=="/display.html" || path=="/alarms.html" || path=="/data.html" || path=="/update.html")
            path="/dashboard.html";
    }
#else
    if(path=="/" || path=="/index.html")path="/receiver.html";
    // The receiver shares the UI helpers, but has a single configuration page.
    bool allowed=false;
    for(const char *asset:{"/receiver.html","/index.js","/styles.css","/theme.css","/color-schemes.css","/favicon.ico"})
        if(path==asset){allowed=true;break;}
    if(!allowed)return {};
#endif
    if(path.empty() || path[0] != '/') return {};
    for(const auto &file : data_files) {
        if(path.compare(1, std::string::npos, file.path)) continue;
        auto dot = path.rfind('.');
        std::string suffix = dot == std::string::npos ? "" : path.substr(dot);
        const char *type = suffix == ".html" ? "text/html; charset=utf-8" :
            suffix == ".js" ? "text/javascript; charset=utf-8" :
            suffix == ".css" ? "text/css; charset=utf-8" :
            suffix == ".json" ? "application/json; charset=utf-8" :
            suffix == ".ico" ? "image/x-icon" : "application/octet-stream";
        return {reinterpret_cast<const char *>(file.data), size_t(file.size), type};
    }
    return {};
}
