/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */


#include <cassert>
#include <functional>
#include "../main/pypilot_client.cpp"

settings_t settings;
int pypilot_discovered;
static int64_t clock_us = 10000000;
extern "C" int64_t esp_timer_get_time() { return clock_us; }
bool wireless_network_available() { return true; }
void display_data_update(display_item_e, float, data_source_e) {}
std::string float_to_str(float value, int) { return std::to_string(value); }

static void until(const std::function<bool()> &ready)
{
    for(int i = 0; i < 1000; i++) {
        if(ready()) return;
        clock_us += 1000;
        usleep(1000);
    }
    assert(false && "socket operation did not complete");
}

static void parser_and_eof()
{
    int pair[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
    assert(net_nonblocking(pair[0]));
    pypilotClient client;
    client.sock = pair[0];
    auto feed = [&](const std::string &bytes) {
        assert(write(pair[1], bytes.data(), bytes.size()) == ssize_t(bytes.size()));
        client.poll();
        assert(client.connected());
    };
    feed("garbage\n");
    assert(client.sock_buffer.empty() && client.map.empty());
    feed("bad\nheading=12\n\n");
    assert(client.sock_buffer.empty() && client.map.size() == 1);
    assert(client.map.at("heading").GetInt() == 12);
    feed("pitch=1");
    assert(client.sock_buffer == "pitch=1" && !client.map.count("pitch"));
    feed("\nmalformed\nroll=2\n");
    assert(client.sock_buffer.empty() && client.map.at("pitch").GetInt() == 1);
    assert(client.map.at("roll").GetInt() == 2);
    feed("badjson=invalid\nheading=14\n");
    assert(!client.map.count("badjson") && client.map.at("heading").GetInt() == 14);
    feed("incomplete");
    close(pair[1]);
    client.poll();
    assert(!client.connected() && client.sock_buffer.empty() && client.map.empty());
    assert(fcntl(pair[0], F_GETFD) == -1 && errno == EBADF);
}

static void connect_and_reconnect()
{
    int listener = socket(AF_INET, SOCK_STREAM, 0);
    assert(listener >= 0 && net_nonblocking(listener));
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    assert(bind(listener, (sockaddr *)&address, sizeof address) == 0);
    assert(listen(listener, 1) == 0);
    socklen_t length = sizeof address;
    assert(getsockname(listener, (sockaddr *)&address, &length) == 0);
    int port = ntohs(address.sin_port);
    pypilotClient client;
    client.watchlist["ap.heading"] = 1;
    for(int attempt = 0; attempt < 2; attempt++) {
        clock_us += 3000000;
        assert(client.connect("127.0.0.1", port));
        until([&] { client.poll(); return client.connected(); });
        int peer = -1;
        until([&] { peer = accept(listener, nullptr, nullptr); return peer >= 0; });
        assert(net_nonblocking(peer));
        std::string watch;
        until([&] {
            char data[256];
            int count = recv(peer, data, sizeof data, 0);
            if(count > 0) watch.append(data, count);
            return watch.find('\n') != std::string::npos;
        });
        assert(watch == "watch={\"ap.heading\":1.0}\n");
        assert(send(peer, "ap.heading=123\n", 15, 0) == 15);
        until([&] { client.poll(); return client.map.count("ap.heading") != 0; });
        assert(client.map.at("ap.heading").GetInt() == 123);
        close(peer);
        until([&] { client.poll(); return client.sock < 0; });
    }
    close(listener);
    clock_us += 3000000;
    client.connect("127.0.0.1", port);
    until([&] { client.poll(); return client.sock < 0; });
}

static void backpressure()
{
    int pair[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
    assert(net_nonblocking(pair[0]) && net_nonblocking(pair[1]));
    int size = 512;
    assert(setsockopt(pair[0], SOL_SOCKET, SO_SNDBUF, &size, sizeof size) == 0);
    std::string original;
    for(int i = 0; i < 15000; i++) original += char('A' + i % 26);
    std::string pending;
    assert(net_queue(pending, original));
    for(int i = 0; i < 10; i++) assert(net_flush(pair[0], pending));
    assert(!pending.empty()); // Force EAGAIN/short writes before reading.
    std::string received;
    until([&] {
        char data[4096];
        int count = recv(pair[1], data, sizeof data, 0);
        if(count > 0) received.append(data, count);
        assert(net_flush(pair[0], pending));
        return received.size() == original.size();
    });
    assert(received == original && pending.empty());
    assert(!net_queue(pending, std::string(16385, 'x')) && pending.empty());
    close(pair[1]);
    assert(net_queue(pending, "closed\n") && !net_flush(pair[0], pending));
    close(pair[0]);
}

int main()
{
    alarm(20); // Regressions must fail instead of hanging the test runner.
    parser_and_eof();
    connect_and_reconnect();
    backpressure();
    alarm(0);
    puts("PASS pypilot: framing, EOF, connect/reconnect, watches, refusal, short writes and backpressure");
}
