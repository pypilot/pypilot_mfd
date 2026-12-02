/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include <cassert>
#include <vector>
#include "../main/nmea.cpp"
#include "../main/route_nmea.cpp"

settings_t settings;
route_info_t route_info;
int pypilot_discovered, signalk_discovered;
static int displayed;
static display_item_e last_item;
static float last_value;
static std::vector<OutputSource> signalk_origins;
extern "C" int64_t esp_timer_get_time() { return 10000000; }
void linux_log(int, const char *, const char *, ...) {}
bool wireless_network_available() { return true; }
bool ais_parse_line(const char *, data_source_e) { return false; }
bool display_data_accepts(display_item_e, data_source_e) { return true; }
void display_data_update(display_item_e item, float value, data_source_e) {
    ++displayed;last_item=item;last_value=value;
}
void history_set_time(uint32_t, int, int, float) {}
static std::vector<std::pair<SerialNmeaPort, std::string>> wired;
bool serial_port_write(const char *s, SerialNmeaPort p) { wired.emplace_back(p, s); return true; }
void signalk_send_instrument(int, float, OutputSource origin) { signalk_origins.push_back(origin); }

static std::string sentence(const char *body)
{
    char tail[8];
    snprintf(tail, sizeof tail, "*%02x\r\n", checksum(body));
    return std::string("$") + body + tail;
}

static std::string drain(int fd)
{
    std::string result;
    char buffer[1024];
    for(;;) {
        int n = recv(fd, buffer, sizeof buffer, 0);
        if(n < 0) { assert(net_would_block()); return result; }
        assert(n > 0);
        result.append(buffer, n);
    }
}

int main()
{
    for(const auto &body: {"IILWY,A,3.5", "IILWY,A,-3.5", "IILWY,A,0"}) {
        assert(nmea_parse_line(sentence(body).c_str(),USB_NMEA_DATA));
        assert(last_item==LEEWAY_ANGLE);
        assert(last_value==strtof(body+8,nullptr));
    }
    const int before_leeway=displayed;
    for(const auto &body: {"IILWY,V,3.5", "IILWY,A,", "IILWY,A,nan", "IILWY,A,inf",
                          "IILWY,A,181", "IILWY,A,-181", "IILWY,A,3.5junk", "IILWY,A,3.5,extra"})
        assert(!nmea_parse_line(sentence(body).c_str(),USB_NMEA_DATA));
    assert(!nmea_parse_line("$IILWY,A,3.5*00",USB_NMEA_DATA));
    assert(displayed==before_leeway);
    puts("PASS NMEA LWY: signed degrees, zero, status, checksum and malformed values");

    assert(nmea_parse_line(sentence("IIHDT,113.4,T").c_str(),USB_NMEA_DATA));
    assert(last_item==TRUE_HEADING && std::abs(last_value-113.4f)<.001f);
    assert(nmea_parse_line(sentence("IIHDT,360,T").c_str(),USB_NMEA_DATA));
    assert(last_item==TRUE_HEADING && last_value==0);
    const int before_heading=displayed;
    for(const auto &body: {"IIHDT,113.4,M", "IIHDT,,T", "IIHDT,nan,T", "IIHDT,inf,T",
                          "IIHDT,-1,T", "IIHDT,361,T", "IIHDT,113.4,Tjunk"})
        assert(!nmea_parse_line(sentence(body).c_str(),USB_NMEA_DATA));
    assert(!nmea_parse_line("$IIHDT,113.4,T*00",USB_NMEA_DATA));
    assert(displayed==before_heading);
    assert(nmea_parse_line(sentence("IIHDM,100.4,M").c_str(),USB_NMEA_DATA));
    assert(last_item==COMPASS_HEADING && std::abs(last_value-100.4f)<.001f);
    puts("PASS NMEA HDT: true/magnetic separation, north wrap, checksum and invalid values");

    assert(nmea_parse_line(sentence("APROT,-180,A").c_str(), WIFI_NMEA_DATA));
    assert(last_item == RATE_OF_TURN && last_value == -3);
    assert(nmea_parse_line(sentence("TIROT,90,A").c_str(), USB_NMEA_DATA));
    assert(last_item == RATE_OF_TURN && last_value == 1.5f);

    struct Route { ClientSock *client; bool *enabled; OutputSources *sources; int peer = -1; };
    Route routes[] = {
        {&nmea_pypilot_client, &settings.output_nmea_pypilot, &settings.output_nmea_pypilot_sources},
        {&nmea_signalk_client, &settings.output_nmea_signalk, &settings.output_nmea_signalk_sources},
        {&nmea_tcp_client, &settings.output_nmea_tcp_client, &settings.output_nmea_tcp_client_sources},
        {&clients[0], &settings.output_nmea_tcp_server, &settings.output_nmea_tcp_server_sources}
    };
    for(auto &r : routes) {
        assert(*r.sources == 1 && !*r.enabled);
        int pair[2];
        assert(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
        assert(net_nonblocking(pair[0]) && net_nonblocking(pair[1]));
        r.client->sock = pair[0]; r.peer = pair[1]; *r.enabled = true;
    }
    settings.input_usb = settings.input_usb_host = true;
    settings.input_rs422_1 = settings.input_rs422_2 = true;
    const std::string unknown = sentence("GPXYZ,unrecognized,type");
    const std::string wind = sentence("IIMWV,90,R,12,N,A");
    const std::string local_wind = sentence("QYMWV,90,R,12,N,A");
    const OutputSource origins[] = {OutputSource::wireless, OutputSource::usb, OutputSource::usb_host, OutputSource::rs422_1, OutputSource::rs422_2, OutputSource::none};
    for(int mask = 0; mask < 32; ++mask) {
        for(int i = 0; i < 4; ++i) *routes[i].sources = (mask + i) % 32;
        for(auto origin : origins) {
            if(origin == OutputSource::wireless) nmea_send("MWV,90,R,12,N,A");
            else if(origin == OutputSource::usb || origin == OutputSource::usb_host)
                assert(serial_receive_nmea(unknown.c_str(), origin == OutputSource::usb ? SerialNmeaPort::usb_device : SerialNmeaPort::usb_host));
            else if(origin == OutputSource::rs422_1 || origin == OutputSource::rs422_2)
                assert(serial_receive_nmea(unknown.c_str(), origin == OutputSource::rs422_1 ? SerialNmeaPort::rs422_1 : SerialNmeaPort::rs422_2));
            else nmea_write_wifi(unknown.c_str(), origin);
            for(auto &r : routes) {
                std::string expected = (*r.sources & unsigned(origin)) ?
                    (origin == OutputSource::wireless ? local_wind : unknown) : "";
                std::string received = drain(r.peer);
                if(received != expected)
                    fprintf(stderr, "sources=%d origin=%u expected=%s received=%s\n", unsigned(*r.sources), unsigned(origin), expected.c_str(), received.c_str());
                assert(received == expected);
            }
        }
        settings.output_signalk_sources = mask;
        settings.output_signalk = true;
        for(auto origin : {OutputSource::usb, OutputSource::usb_host, OutputSource::rs422_1, OutputSource::rs422_2, OutputSource::none}) {
            signalk_origins.clear();
            assert(nmea_parse_line(wind.c_str(), USB_NMEA_DATA, origin));
            assert(signalk_origins.size() == ((mask & unsigned(origin)) ? 2U : 0U));
            for(auto recorded : signalk_origins) assert(recorded == origin);
        }
    }
    settings.output_signalk_sources = 7;
    settings.output_signalk = false;
    signalk_origins.clear();
    assert(nmea_parse_line(wind.c_str(), USB_NMEA_DATA, OutputSource::usb));
    assert(signalk_origins.empty() && settings.output_signalk_sources == 7);
    settings.output_signalk = true;
    for(auto &r : routes) {
        // Every network input remains display-only, even with all sources selected.
        *r.sources = 7;
        int before = displayed;
        assert(send(r.peer, wind.data(), wind.size(), 0) == int(wind.size()));
        assert(poll_client(*r.client, true, true, *r.sources, OutputSource::nmea_pypilot));
        assert(displayed == before + 2 && signalk_origins.empty());
        for(auto &other : routes) assert(drain(other.peer).empty());
        // Changing selections or disabling Output discards queued old-route data.
        r.client->pending = "old USB data";
        *r.sources = 1;
        assert(poll_client(*r.client, true, true, *r.sources, OutputSource::nmea_pypilot));
        assert(drain(r.peer).empty());
        r.client->pending = "old wireless data";
        *r.enabled = false;
    }
    nmea_send("MWV,90,R,12,N,A");
    for(auto &r : routes) {
        assert(drain(r.peer).empty() && r.client->pending.empty() && *r.sources == 1);
        *r.enabled = true;
    }
    nmea_send("MWV,90,R,12,N,A");
    for(auto &r : routes) {
        assert(drain(r.peer) == local_wind);
        r.client->close(); close(r.peer);
    }
    // Every wired destination can independently select every other NMEA source.
    struct WiredRoute { SerialNmeaPort port; OutputSource self; bool *enabled; OutputSources *sources; };
    WiredRoute wired_routes[] = {
        {SerialNmeaPort::usb_device, OutputSource::usb, &settings.output_usb, &settings.output_usb_sources},
        {SerialNmeaPort::usb_host, OutputSource::usb_host, &settings.output_usb_host, &settings.output_usb_host_sources},
        {SerialNmeaPort::rs422_1, OutputSource::rs422_1, &settings.output_rs422_1, &settings.output_rs422_1_sources},
        {SerialNmeaPort::rs422_2, OutputSource::rs422_2, &settings.output_rs422_2, &settings.output_rs422_2_sources}
    };
    for(auto &r : wired_routes) *r.enabled = true;
    for(unsigned mask = 0; mask <= all_output_sources; ++mask) {
        for(auto &r : wired_routes) *r.sources = mask;
        for(const auto &entry : output_source_names) {
            wired.clear(); serial_write_nmea(unknown.c_str(), entry.source);
            size_t n = 0;
            for(auto &r : wired_routes)
                if((mask & unsigned(entry.source)) && entry.source != r.self) {
                    assert(n < wired.size() && wired[n].first == r.port && wired[n].second == unknown); ++n;
                }
            assert(wired.size() == n);
        }
    }
    // All four network inputs forward raw unknown sentences to selected serial
    // outputs, but never back to a network peer or through Signal K conversion.
    for(auto origin : {OutputSource::nmea_pypilot, OutputSource::nmea_signalk,
                      OutputSource::nmea_tcp_client, OutputSource::nmea_tcp_server}) {
        int pair[2]; assert(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
        assert(net_nonblocking(pair[0]) && net_nonblocking(pair[1]));
        ClientSock client; client.sock = pair[0];
        for(auto &r : wired_routes) *r.sources = unsigned(origin);
        wired.clear(); signalk_origins.clear();
        assert(send(pair[1], unknown.data(), unknown.size(), 0) == int(unknown.size()));
        assert(poll_client(client, true, true, 31, origin));
        assert(wired.size() == 4 && signalk_origins.empty() && drain(pair[1]).empty());
        for(auto &line : wired) assert(line.second == unknown);
        wired.clear();
        const char *bad = "$GPXYZ,bad*00\r\n";
        send(pair[1], bad, strlen(bad), 0);
        assert(poll_client(client, true, true, 31, origin)); assert(wired.empty());
        send(pair[1], unknown.data(), unknown.size(), 0);
        assert(poll_client(client, false, true, 31, origin)); assert(wired.empty());
        client.close(); close(pair[1]);
    }
    puts("PASS output routing: all source masks, four wired and four network interfaces, self-echo suppression, unknown sentences, no network relay, queue invalidation");
}
