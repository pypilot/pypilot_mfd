/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include "Arduino.h"
#include "net_socket.h"
#include "wireless.h"

#include "rapidjson/document.h"
#include "rapidjson/writer.h"
#include "rapidjson/stringbuffer.h"

#include "zeroconf.h"
#include "pypilot_client.h"
#include "settings.h"
#include "display.h"
#include "utils.h"

#include <map>
#include <list>

struct pypilotClient
{
    pypilotClient();

    bool connect(std::string, int port=23322);
    void disconnect(bool message=true);
    bool connected() { return sock >= 0 && !connecting; }
    //bool receive(std::string &name, JSONVar &value);

    void set(const std::string name, const std::string value);

    void poll();

    //bool info(std::string name, JSONVar &info);
    
    //JSONVar list;

    std::string host;

    int      sock = -1;
    std::string   sock_buffer;
    std::string pending;

    std::map<std::string, rapidjson::Document> map;
    std::map<std::string, float> watchlist;
    bool connecting = false;
    void instrument(const std::string &key, const rapidjson::Value &value);
    double gps_timestamp = 0;
    int64_t connect_time = -3000000;
};

pypilotClient::pypilotClient()
{
}

bool pypilotClient::connect(std::string h, int port)
{
    int64_t now = esp_timer_get_time();
    if(now - connect_time < 3000000 || h.empty()) return false;
    connect_time = now;
    host = h;
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    if(inet_pton(AF_INET, host.c_str(), &address.sin_addr) != 1) return false;

    sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if(sock < 0) return false;
    if(!net_nonblocking(sock)) { disconnect(false); return false; }
    int result = ::connect(sock, (sockaddr *)&address, sizeof address);
    if(result < 0 && errno != EINPROGRESS) {
        disconnect(false);
        return false;
    }
    connecting = true;
    return true;
}

void pypilotClient::disconnect(bool message)
{
    if(sock >= 0) {
        if(message)
            printf("pypilot client disconnect\n");
        close(sock);
    }
    sock = -1;
    connecting = false;
    map.clear();
    gps_timestamp = 0;
    sock_buffer.clear();
    pending.clear();
}

/*
bool pypilotClient::receive(std::string &name, Json::Value &value)
{
    if(map.empty())
        return false;

    std::map<std::string, Json::Value>::iterator it = m_map.begin();
    name = it->first;
    value = it->second;
    m_map.erase(it);
    return true;
    }*/

void pypilotClient::set(const std::string name, const std::string json)
{
    if(!connected()) return;
    if(!net_queue(pending, name + "=" + json + "\n") || !net_flush(sock, pending))
        disconnect();
}

/*
bool pypilotClient::info(std::string name, JSONVar &info)
{
    info = m_list[name.c_str()];
    return !info.isNull();
}*/

/*
void pypilotClient::update_watchlist(std::map<std::string, float> &watchlist_)
{
    JSONVar request;
    // watch new keys we weren't watching
    for(std::map<std::string, float>::iterator it = watchlist_.begin(); it != watchlist_.end(); it++)
        if(m_watchlist_.find(it->first) == m_watchlist_.end())
            request[it->first] = it->second;

    // unwatch old keys we don't need
    for(std::map<std::string, float>::iterator it = watchlist.begin(); it != watchlist.end(); it++)
        if(watchlist.find(it->first) == watchlist.end())
            request[it->first] = false;

    if(request.size())
        set("watch", request);
    watchlist = watchlist_;
    }*/

void pypilotClient::poll()
{
    if(sock < 0) return;
    if(connecting) {
        int status = net_connect_status(sock);
        if(status < 0 || esp_timer_get_time() - connect_time >= 10000000) {
            disconnect(false);
            return;
        }
        if(!status) return;
        connecting = false;
        printf("pypilot client connected to %s\n", host.c_str());
        if(!watchlist.empty()) {
            rapidjson::StringBuffer s;
            rapidjson::Writer<rapidjson::StringBuffer> writer(s);
            writer.SetMaxDecimalPlaces(6);
            writer.StartObject();
            for(auto &watch : watchlist) {
                writer.Key(watch.first.c_str());
                writer.Double(watch.second);
            }
            writer.EndObject();
            set("watch", s.GetString());
        }
        if(sock < 0) return;
    }
    if(!net_flush(sock, pending)) { disconnect(); return; }

    // Limit each poll so a busy peer cannot monopolize the display loop.
    for(int reads = 0; reads < 16; reads++) {
        char buf[1024];
        int ret = recv(sock, buf, sizeof buf, 0);
        if(ret < 0) {
            if(!net_would_block()) disconnect();
            return;
        }
        if(ret == 0) {
            disconnect();
            return;
        }
        sock_buffer.append(buf, ret);
        if(sock_buffer.length() >= 64*1024) {
            printf("pypilot client input buffer overflow\n");
            disconnect();
            return;
        }

        size_t start = 0, line_end;
        while((line_end = sock_buffer.find('\n', start)) != std::string::npos) {
            size_t c = sock_buffer.find('=', start);
            if(c == std::string::npos || c >= line_end) {
                printf("pypilot client: Error parsing - %.*s\n", int(line_end-start), sock_buffer.c_str()+start);
                start = line_end + 1;
                continue;
            }
            std::string key = sock_buffer.substr(start, c-start);
            std::string value = sock_buffer.substr(c+1, line_end-c-1);
            start = line_end + 1;
            rapidjson::Document &d = map[key];
            if(d.Parse(value.c_str()).HasParseError()) {
                printf("pypilot client: Error parsing message - %s=%s\n", key.c_str(), value.c_str());
                map.erase(key);
            } else instrument(key, d);
        }
        sock_buffer.erase(0, start);
    }
}

// These are native pypilot units (degrees, knots); rudder is port-positive
// in pypilot and starboard-positive in NMEA/Signal K.
static constexpr float default_watch_period = 0.5f;
static const struct {
    const char *key;
    display_item_e item;
    float scale;
    float period = default_watch_period;
} instruments[] = {
    {"imu.heading_lowpass", COMPASS_HEADING, 1, 0.2f},
    {"imu.pitch", PITCH, 1, 0.2f}, {"imu.roll", HEEL, 1, 0.2f},
    {"imu.headingrate_lowpass", RATE_OF_TURN, 1, 0.2f},
    {"wind.speed", WIND_SPEED, 1}, {"wind.direction", WIND_ANGLE, 1},
    {"truewind.speed", TRUE_WIND_SPEED, 1}, {"truewind.direction", TRUE_WIND_ANGLE, 1},
    {"water.speed", WATER_SPEED, 1}, {"rudder.angle", RUDDER_ANGLE, -1},
};

void pypilotClient::instrument(const std::string &key, const rapidjson::Value &value)
{
    if(!settings.input_pypilot) return;
    if(key == "gps.fix" && value.IsObject()) {
        auto source = map.find("gps.source");
        if(source != map.end() && source->second.IsString() && !strcmp(source->second.GetString(), "none")) return;
        if(!value.HasMember("timestamp") || !value["timestamp"].IsNumber()) return;
        double stamp = value["timestamp"].GetDouble();
        if(!std::isfinite(stamp) || stamp <= gps_timestamp) return;
        gps_timestamp = stamp;
        const struct { const char *name; display_item_e item; } fields[] = {
            {"lat", LATITUDE}, {"lon", LONGITUDE}, {"speed", GPS_SPEED}, {"track", GPS_HEADING}
        };
        for(auto &field : fields)
            if(value.HasMember(field.name) && value[field.name].IsNumber()) {
                double v = value[field.name].GetDouble();
                if((field.item == LATITUDE && std::abs(v) > 90) || (field.item == LONGITUDE && std::abs(v) > 180)) continue;
                display_data_update(field.item, v, PYPILOT_DATA);
            }
        return;
    }
    if(!value.IsNumber()) return;
    auto dot = key.find('.');
    if(dot != std::string::npos && key.compare(0, 4, "imu.")) {
        auto source = map.find(key.substr(0, dot) + ".source");
        if(source != map.end() && source->second.IsString() && !strcmp(source->second.GetString(), "none")) return;
    }
    for(auto &instrument : instruments)
        if(key == instrument.key) {
            display_data_update(instrument.item, value.GetDouble() * instrument.scale, PYPILOT_DATA);
            break;
        }
}

static pypilotClient pypilot_client;
static uint64_t strobe_time;

void pypilot_client_strobe() {
    strobe_time = esp_timer_get_time();
}

void pypilot_client_poll() {
    static bool instruments_watched = false;
    if(!instruments_watched) {
        for(const auto &instrument : instruments)
            pypilot_client.watchlist[instrument.key] = instrument.period;
        for(auto key : {"gps.fix", "gps.source", "wind.source", "truewind.source", "water.source", "rudder.source"}) pypilot_watch(key);
        instruments_watched = true;
    }
    if(settings.pypilot_addr != pypilot_client.host) {
        pypilot_client.disconnect();
        pypilot_client.host = settings.pypilot_addr;
        pypilot_client.connect_time = -3000000;
    }
    if(!wireless_network_available() || !settings.input_pypilot) {
        if(pypilot_client.sock >= 0) pypilot_client.disconnect();
        pypilot_client.connect_time = -3000000;
        return;
    }
    if(pypilot_client.sock < 0)
        pypilot_client.connect(settings.pypilot_addr);
    if(pypilot_client.sock >= 0) {
        pypilot_client.poll();
        if(pypilot_client.connected())
            display_data_update(PYPILOT, 0, PYPILOT_DATA);
        else if(pypilot_client.sock < 0)
            pypilot_discovered = 0;
    }
}

void pypilot_watch(std::string key)
{
    pypilot_client.watchlist.emplace(key, default_watch_period);
}

std::string pypilot_client_value(std::string key, int digits) {
    if(pypilot_client.map.find(key) == pypilot_client.map.end())
        return "N/A";

    rapidjson::Document &d = pypilot_client.map[key];
    if(d.IsString())
        return d.GetString();

    if(d.IsNumber())
        return float_to_str(d.GetDouble(), digits);

    if(d.IsBool())
        return d.GetBool() ? "true" : "false";

    printf("unhandled pypilot client value %s\n", key.c_str());
    return "";
}
