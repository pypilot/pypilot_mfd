/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@proton.me>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include <math.h>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <cinttypes>

#include <esp_log.h>
#include <esp_timer.h>
#include "net_socket.h"
#include <errno.h>

#include "settings.h"
#include "display.h"
#include "nmea.h"
#include "route_nmea.h"
#include "zeroconf.h"
#include "ais.h"
#include "history.h"
#include "serial.h"
#include "wireless.h"
#include "signalk.h"
#ifdef CONFIG_IDF_TARGET_ESP32S3
#include "usb_serial_protocol.h"
#endif

#define TAG "nmea"

static uint8_t checksum(const char *buf, int len=-1)
{
    uint8_t cksum = 0;
    int i=0;
    while(*buf) {
        cksum ^= *buf++;
        if(++i == len)
            break;
    }
    return cksum;
}

float convert_decimal_ll(float decll)
{
    float degrees;
    float minutes = modff(decll/100, &degrees)*100;
    return degrees + minutes / 60;
}

#ifdef CONFIG_IDF_TARGET_ESP32S3
static bool prefix(const char *line, const char *prefix)
{
    return line[3] == prefix[0] && line[4] == prefix[1] && line[5] == prefix[2];
}

static const char *comma(const char *start, int count)
{
    while(count) {
        start++;
        if(*start == ',')
            count--;
        if(!*start)
            return 0;
    }
    return start;
}

bool nmea_parse_line(const char *line, data_source_e source, OutputSource origin)
{
    //printf("nmea parse line %d %s\n", source, line);
    // check checksum
    int len=strlen(line);
    if(len < 10 || len > 180)
        return false;

    // ensure line starts with $ or !
    if(line[0] != '$' && line[0] != '!')
        return false;

    // find the '*' that separates data from checksum
    int indstar=len-1;
    while(line[indstar]!='*')
        if(--indstar == 0)
            return false;

    int cksum = strtol(line+indstar+1, 0, 16);
    if(cksum != checksum(line+1, indstar-1))
        return false;

    if(line[0] == '!') // probably AIS
        return ais_parse_line(line, source);

    bool output = output_source_enabled(settings.output_signalk, settings.output_signalk_sources & local_output_sources, origin);
    const auto nmea_data_update = [output, origin](display_item_e item, float value, data_source_e source) {
        if(output) signalk_send_instrument(item, value, origin);
        display_data_update(item, value, source);
    };

    const char *c1 = line+6;
    if(prefix(line, "LWY")) {
        // $--LWY,A,x.x*hh: signed degrees, positive slippage to starboard.
        char status;
        float angle;
        int end=0;
        if(sscanf(c1, ",%c,%f%n", &status, &angle, &end)!=2 || status!='A' ||
           c1[end]!='*' || !std::isfinite(angle) || fabsf(angle)>180)
            return false;
        nmea_data_update(LEEWAY_ANGLE, angle, source);
        return true;
    }
    if(prefix(line, "MWV")) {
        float dir, spd;
        char ref, unit, status;
        if(sscanf(c1, ",%f,%c,%f,%c,%c", &dir, &ref, &spd, &unit, &status) != 5 || status != 'A')
            return false;
        if(unit == 'M') spd /= .514444444f;
        else if(unit == 'K') spd /= 1.852f;
        else if(unit != 'N') return false;

        if(ref == 'R') {
            nmea_data_update(WIND_ANGLE, dir, source);
            nmea_data_update(WIND_SPEED, spd, source);
            return true;
        } if(ref == 'T') {
            nmea_data_update(TRUE_WIND_ANGLE, dir, source);
            nmea_data_update(TRUE_WIND_SPEED, spd, source);
            return true;
        }
        return false;
    }

    if(prefix(line, "MWD")) {
        float dir, spd;
        char ref;
        if(sscanf(c1, ",%f,%c,", &dir, &ref) != 3)
            return false;

        const char *c5 = comma(c1, 4);
        if(!c5) return false;
        if(sscanf(c5, ",%f,N", &spd) != 1)
            return false;
        
        nmea_data_update(TRUE_WIND_ANGLE, dir, source);
        nmea_data_update(TRUE_WIND_SPEED, spd, source);
        return true;
    }

    if(prefix(line, "VWR") || prefix(line, "VWT")) {
        float dir, spd;
        char ref;
        if(sscanf(c1, ",%f,%c,", &dir, &ref) != 3)
            return false;

        if(ref == 'L')
            dir = -dir;
        else if(ref != 'R')
            return false;

        const char *c5 = comma(c1, 4);
        if(!c5) return false;
        if(sscanf(c5, ",%f,N", &spd) != 1)
            return false;

        if(line[5] == 'T') {
            nmea_data_update(WIND_ANGLE, dir, source);
            nmea_data_update(WIND_SPEED, spd, source);
        } else {
            nmea_data_update(TRUE_WIND_ANGLE, dir, source);
            nmea_data_update(TRUE_WIND_SPEED, spd, source);
        }
        return true;
    }
    
    if(prefix(line, "MDA")) {
        float pressure, temperature;
        const char *c3 = comma(c1, 2); // skip ahead 2 commas
        if(!c3) return false;

        char unit;
        if(sscanf(c3, ",%f,%c", &pressure, &unit) != 2 || unit != 'B')
            return false;
        nmea_data_update(BAROMETRIC_PRESSURE, pressure, source);

        const char *c5 = comma(c3, 2);
        if(!c5) return false;
        if(sscanf(c5, ",%f,%c", &temperature, &unit) != 2 || unit != 'C')
            return false;
        nmea_data_update(AIR_TEMPERATURE, temperature, source);

        const char *c7 = comma(c5, 2);
        if(!c7) return false;
        if(sscanf(c7, ",%f,%c", &temperature, &unit) != 2 || unit != 'C')
            return false;
        nmea_data_update(WATER_TEMPERATURE, temperature, source);
    } else

    if(prefix(line, "MTA")) {
        float air_temp;
        char unit;
        if(sscanf(c1, ",%f,%c", &air_temp, &unit) != 2)
            return false;
        if(unit == 'F')
            air_temp = (air_temp-32)*.555f;
        else if(unit != 'C')
            return false;
        nmea_data_update(AIR_TEMPERATURE, air_temp, source);
    } else

    if(prefix(line, "RMB") || prefix(line, "APB")) {
        if(!display_data_accepts(ROUTE_INFO, source)) return true;
        auto parsed = route_parse_nmea(line,source);
        if(parsed == route_parse_result::updated) nmea_data_update(ROUTE_INFO,0,source);
        return parsed != route_parse_result::invalid;
    } else

    if(prefix(line, "RMC")) {
        int hour, minute;
        float second;
        float latitude, longitude;
        char status, lat_sign, lon_sign;
        float speed, track;
        uint32_t date;
        int ret1 = sscanf(c1, ",%02d%02d%f,%c", &hour, &minute, &second, &status);

        if(ret1 != 4) return false;
        nmea_data_update(TIME, (hour*60+minute)*60+second, source);
        if(status != 'A') return true;
        const char *c3 = comma(c1, 2);
        if(!c3) return false;
        int ret2 = sscanf(c3, ",%f,%c,%f,%c",
                          &latitude, &lat_sign, &longitude, &lon_sign);
        if(ret2 == 4) {
            if(lat_sign == 'S')
                latitude = -latitude;
            else if(lat_sign != 'N')
                return false;
            nmea_data_update(LATITUDE, convert_decimal_ll(latitude), source);

            if(lon_sign == 'W')
                longitude = -longitude;
            else if(lon_sign != 'E')
                return false;
            nmea_data_update(LONGITUDE, convert_decimal_ll(longitude), source);
        }

        const char *c7 = comma(c3, 4);
        if(!c7) return false;
        if(sscanf(c7, ",%f", &speed) == 1)
            nmea_data_update(GPS_SPEED, speed, source);

        const char *c8 = comma(c7, 1);
        if(!c8) return false;
        if(sscanf(c8, ",%f", &track) == 1)
            nmea_data_update(GPS_HEADING, track, source);

        const char *c9 = comma(c8, 1);
        if(!c9) return false;
        if(sscanf(c9, ",%" SCNu32, &date) == 1)
            // we have a time fix
            history_set_time(date, hour, minute, second);
    } else

    if(prefix(line, "VHW")) {
        const char *c5 = comma(c1, 4);
        if(!c5) return false;
        float speed;
        char unit;
        if(sscanf(c5, ",%f,%c", &speed, &unit) != 2 || unit != 'N')
            return false;
        nmea_data_update(WATER_SPEED, speed, source);
    } else

    if(prefix(line, "HDT")) {
        float heading;
        int end=0;
        char unit;
        if(sscanf(c1, ",%f,%c%n", &heading, &unit, &end)!=2 || unit!='T' ||
           c1[end]!='*' || !std::isfinite(heading) || heading<0 || heading>360)
            return false;
        nmea_data_update(TRUE_HEADING, heading==360?0:heading, source);
    } else

    if(prefix(line, "HDM")) {
        float heading;
        char unit;
        if(sscanf(c1, ",%f,%c", &heading, &unit) != 2 || unit != 'M')
            return false;

        nmea_data_update(COMPASS_HEADING, heading, source);
    } else

    if(prefix(line, "XDR")) {
        float value;
        const char *c4 = comma(c1, 3);
        char unit;
        if(!c4) return false;
        if(sscanf(c1, ",A,%f,%c", &value, &unit) != 2)
            return false;
        if(strncmp(c4, ",ROLL", 5) == 0)
            nmea_data_update(HEEL, value, source);
        else if(strncmp(c4, ",PTCH", 5) == 0)
            nmea_data_update(PITCH, value, source);
    } else

    if(prefix(line, "ROT")) {
        float rate;
        char unit;
        if(sscanf(c1, ",%f,%c", &rate, &unit) != 2 || unit != 'A')
            return false;

        nmea_data_update(RATE_OF_TURN, rate / 60.0f, source);
    } else

    if(prefix(line, "RSA")) {
        float angle;
        char unit;
        if(sscanf(c1, ",%f,%c", &angle, &unit) != 2 || unit != 'A')
            return false;

        nmea_data_update(RUDDER_ANGLE, angle, source);
    } else

        return false;

    return true;
}
#endif

struct ClientSock
{
    int sock = -1;
    bool connecting = false;
    int64_t time = -10000000;
    std::string data, pending, addr;
    int port = 0;
    int output_sources = -1;

    void close() {
        if(sock >= 0) {
            ESP_LOGI(TAG, "nmea close client");
            ::close(sock);
        }
        sock = -1;
        connecting = false;
        data.clear();
        pending.clear();
    }
};

static int server_sock = -1;
static ClientSock nmea_tcp_client, nmea_pypilot_client;
#ifdef CONFIG_IDF_TARGET_ESP32S3
static ClientSock nmea_signalk_client;
#endif
static ClientSock clients[5];

// The receiver reuses the TCP transport with wireless-only output and no
// input settings. The MFD retains its configurable inputs and source masks.
static bool nmea_input_enabled([[maybe_unused]] OutputSource port)
{
#ifdef CONFIG_IDF_TARGET_ESP32S3
    switch(port) {
    case OutputSource::nmea_pypilot:return settings.input_nmea_pypilot;
    case OutputSource::nmea_signalk:return settings.input_nmea_signalk;
    case OutputSource::nmea_tcp_client:return settings.input_nmea_tcp_client;
    case OutputSource::nmea_tcp_server:return settings.input_nmea_tcp_server;
    default:break;
    }
#endif
    return false;
}
static unsigned nmea_output_sources([[maybe_unused]] OutputSource port)
{
#ifdef CONFIG_IDF_TARGET_ESP32S3
    switch(port) {
    case OutputSource::nmea_pypilot:return settings.output_nmea_pypilot_sources;
    case OutputSource::nmea_signalk:return settings.output_nmea_signalk_sources;
    case OutputSource::nmea_tcp_client:return settings.output_nmea_tcp_client_sources;
    case OutputSource::nmea_tcp_server:return settings.output_nmea_tcp_server_sources;
    default:return 0;
    }
#else
    return unsigned(OutputSource::wireless);
#endif
}

static void close_server()
{
    for(auto &client : clients) client.close();
    if(server_sock >= 0) ::close(server_sock);
    server_sock = -1;
}

static void connect_client(ClientSock &client, const std::string &addr, int port)
{
    if(client.addr != addr || client.port != port) {
        client.close();
        client.addr = addr;
        client.port = port;
        client.time = -10000000;
    }
    int64_t now = esp_timer_get_time();
    if(client.sock >= 0 || now - client.time < 10000000) return;
    if(addr.empty() || port <= 0 || port > 65535) return;
    client.time = now;
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    if(inet_pton(AF_INET, addr.c_str(), &address.sin_addr) != 1) return;
    client.sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if(client.sock < 0) return;
    if(!net_nonblocking(client.sock)) { client.close(); return; }
    int result = connect(client.sock, (sockaddr *)&address, sizeof address);
    if(result < 0 && errno != EINPROGRESS) { client.close(); return; }
    client.connecting = true;
}

static void connect_server()
{
    static int server_port;
    static int64_t last_attempt = -10000000;
    if(settings.nmea_tcp_server_port != server_port) {
        close_server();
        server_port = settings.nmea_tcp_server_port;
        last_attempt = -10000000;
    }
    if(server_sock >= 0 || server_port <= 0 || server_port > 65535) return;
    int64_t now = esp_timer_get_time();
    if(now - last_attempt < 10000000) return;
    last_attempt = now;
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons(server_port);
    server_sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if(server_sock < 0) return;
    int opt = 1;
    setsockopt(server_sock, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof opt);
    if(!net_nonblocking(server_sock) ||
       bind(server_sock, (sockaddr *)&address, sizeof address) < 0 ||
       listen(server_sock, 5) < 0) {
        ESP_LOGE(TAG, "NMEA server setup failed: errno %d", errno);
        close_server();
        return;
    }
    ESP_LOGI(TAG, "NMEA server listening on %d", server_port);
}

static void configure_output(ClientSock &client, bool enabled, int sources)
{
    int active = enabled ? sources : 0;
    if(client.output_sources != active) {
        client.pending.clear();
        client.output_sources = active;
    }
}

static bool poll_client(ClientSock &client, bool input, bool output, int sources, OutputSource origin)
{
    configure_output(client, output, sources);
    if(client.sock < 0) return true;
    if(client.connecting) {
        int status = net_connect_status(client.sock);
        if(status < 0 || esp_timer_get_time() - client.time >= 10000000) {
            client.close();
            return false;
        }
        if(!status) return true;
        client.connecting = false;
        ESP_LOGI(TAG, "NMEA connected to %s:%d", client.addr.c_str(), client.port);
    }
    if(!output) client.pending.clear();
    if(!net_flush(client.sock, client.pending)) { client.close(); return false; }
    if(!input) client.data.clear();
    for(int reads = 0; reads < 16; reads++) {
        char buf[512];
        int count = recv(client.sock, buf, sizeof buf, 0);
        if(count < 0) {
            if(net_would_block()) return true;
            client.close();
            return false;
        }
        if(!count) { client.close(); return false; }
#ifdef CONFIG_IDF_TARGET_ESP32S3
        if(!input) continue;
        client.data.append(buf, count);
        size_t start = 0, end;
        while((end = client.data.find('\n', start)) != std::string::npos) {
            std::string line = client.data.substr(start, end-start);
            if(!line.empty() && line.back() == '\r') line.pop_back();
            if(usb_nmea_valid(line)) {
                nmea_parse_line(line.c_str(), WIFI_NMEA_DATA);
                line += "\r\n";
                serial_write_nmea(line.c_str(), origin);
            }
            start = end + 1;
        }
        client.data.erase(0, start);
        if(client.data.size() > 4096) { client.close(); return false; }
#endif
    }
    return true;
}

static void poll_server()
{
    if(server_sock < 0) return;
    sockaddr_in address{};
    socklen_t length = sizeof address;
    int sock = accept(server_sock, (sockaddr *)&address, &length);
    if(sock >= 0) {
        ClientSock *slot = nullptr;
        for(auto &client : clients)
            if(client.sock < 0) { slot = &client; break; }
        if(!slot || !net_nonblocking(sock)) ::close(sock);
        else {
            int keepalive = 1;
            setsockopt(sock, SOL_SOCKET, SO_KEEPALIVE, &keepalive, sizeof keepalive);
            slot->sock = sock;
            char addr[INET_ADDRSTRLEN];
            inet_ntop(AF_INET, &address.sin_addr, addr, sizeof addr);
            ESP_LOGI(TAG, "NMEA accepted %s", addr);
        }
    } else if(!net_would_block()) {
        ESP_LOGE(TAG, "NMEA accept failed: errno %d", errno);
        close_server();
        return;
    }
    for(auto &client : clients)
        poll_client(client, nmea_input_enabled(OutputSource::nmea_tcp_server), settings.output_nmea_tcp_server, nmea_output_sources(OutputSource::nmea_tcp_server), OutputSource::nmea_tcp_server);
}

void nmea_poll()
{
    if(!wireless_network_available()) {
        close_server();
        nmea_tcp_client.close();
        nmea_pypilot_client.close();
        nmea_pypilot_client.time = -10000000;
#ifdef CONFIG_IDF_TARGET_ESP32S3
        nmea_signalk_client.close();
#endif
        return;
    }
    int64_t now = esp_timer_get_time();
    static int64_t last_poll_time = -1000;
    if(now - last_poll_time < 1000) return;
    last_poll_time = now;

    if(nmea_input_enabled(OutputSource::nmea_pypilot) || settings.output_nmea_pypilot) {
        connect_client(nmea_pypilot_client, settings.pypilot_addr, 20220);
        if(!poll_client(nmea_pypilot_client, nmea_input_enabled(OutputSource::nmea_pypilot), settings.output_nmea_pypilot, nmea_output_sources(OutputSource::nmea_pypilot), OutputSource::nmea_pypilot))
            pypilot_discovered = 0;
    } else nmea_pypilot_client.close();
#ifdef CONFIG_IDF_TARGET_ESP32S3
    if(settings.input_nmea_signalk || settings.output_nmea_signalk) {
        connect_client(nmea_signalk_client, settings.signalk_addr, 10110);
        if(!poll_client(nmea_signalk_client, settings.input_nmea_signalk, settings.output_nmea_signalk, settings.output_nmea_signalk_sources, OutputSource::nmea_signalk))
            signalk_discovered = 0;
    } else nmea_signalk_client.close();
#endif
    if(nmea_input_enabled(OutputSource::nmea_tcp_client) || settings.output_nmea_tcp_client) {
        connect_client(nmea_tcp_client, settings.nmea_tcp_client_addr, settings.nmea_tcp_client_port);
        poll_client(nmea_tcp_client, nmea_input_enabled(OutputSource::nmea_tcp_client), settings.output_nmea_tcp_client, nmea_output_sources(OutputSource::nmea_tcp_client), OutputSource::nmea_tcp_client);
    } else nmea_tcp_client.close();
    if(nmea_input_enabled(OutputSource::nmea_tcp_server) || settings.output_nmea_tcp_server) {
        connect_server();
        poll_server();
    } else close_server();
}

static void write_nmea_client(ClientSock &client, const char *buf, bool enabled, int sources, OutputSource origin)
{
    configure_output(client, enabled, sources);
    if(!output_source_enabled(enabled, sources, origin)) return;
    if(client.sock < 0 || client.connecting) return;
    if(!net_queue(client.pending, buf) || !net_flush(client.sock, client.pending))
        client.close();
}

void nmea_write_wifi(const char *buf, OutputSource origin)
{
    if(!(unsigned(origin) & local_output_sources) || !wireless_network_available()) return;
    write_nmea_client(nmea_pypilot_client, buf, settings.output_nmea_pypilot, nmea_output_sources(OutputSource::nmea_pypilot), origin);
#ifdef CONFIG_IDF_TARGET_ESP32S3
    write_nmea_client(nmea_signalk_client, buf, settings.output_nmea_signalk, settings.output_nmea_signalk_sources, origin);
#endif
    write_nmea_client(nmea_tcp_client, buf, settings.output_nmea_tcp_client, nmea_output_sources(OutputSource::nmea_tcp_client), origin);
    for(auto &client : clients)
        write_nmea_client(client, buf, settings.output_nmea_tcp_server, nmea_output_sources(OutputSource::nmea_tcp_server), origin);
}

void nmea_send(const char *buf)
{
    char buf2[64];

    snprintf(buf2, sizeof buf2, "$QY%s*%02x\r\n", buf, 0x08^checksum(buf));
    serial_write_nmea(buf2);
    nmea_write_wifi(buf2, OutputSource::wireless);
}
