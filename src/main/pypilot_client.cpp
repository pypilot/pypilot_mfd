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
    void disconnect();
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
    if(!net_nonblocking(sock)) { disconnect(); return false; }
    int result = ::connect(sock, (sockaddr *)&address, sizeof address);
    if(result < 0 && errno != EINPROGRESS) {
        disconnect();
        return false;
    }
    connecting = true;
    return true;
}

void pypilotClient::disconnect()
{
    if(sock >= 0) {
        printf("pypilot client disconnect\n");
        close(sock);
    }
    sock = -1;
    connecting = false;
    map.clear();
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
            disconnect();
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
            }
        }
        sock_buffer.erase(0, start);
    }
}

static pypilotClient pypilot_client;
static uint64_t strobe_time;

void pypilot_client_strobe() {
    strobe_time = esp_timer_get_time();
}

void pypilot_client_poll() {
    if(settings.pypilot_addr != pypilot_client.host) {
        pypilot_client.disconnect();
        pypilot_client.host = settings.pypilot_addr;
        pypilot_client.connect_time = -3000000;
    }
    if(!wireless_network_available() || esp_timer_get_time() - strobe_time > 5000000ULL) {
        if(pypilot_client.sock >= 0) pypilot_client.disconnect();
        return;
    }
    if(pypilot_client.sock < 0)
        pypilot_client.connect(settings.pypilot_addr);
    if(pypilot_client.sock >= 0) {
        pypilot_client.poll();
        if(pypilot_client.connected())
            display_data_update(PYPILOT, 0, WIFI_DATA);
        else if(pypilot_client.sock < 0)
            pypilot_discovered = 0;
    }
}

void pypilot_watch(std::string key)
{
    pypilot_client.watchlist[key] = 1.f; // 1 second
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
