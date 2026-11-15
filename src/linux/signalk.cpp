/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include "platform.h"
#include "settings.h"
#include "signalk.h"
#include "signalk_protocol.h"
#include "wireless.h"
#include <curl/curl.h>
#include <poll.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace {
struct Config {
    std::string address, token;
    int port = 0;
    bool enabled = false;
    bool operator==(const Config &other) const = default;
};
struct Message { std::string text; int64_t received; };
std::mutex mutex;
std::condition_variable wake;
std::thread worker;
std::atomic<bool> stopping{false};
std::atomic<unsigned> generation{0};
Config config;
std::deque<Message> incoming;
size_t queued_bytes = 0;
SignalKDecoder decoder;
constexpr size_t message_limit = 65536, queue_limit = 262144;
struct Session {
    unsigned version;
    bool cancelled() const { return stopping || generation != version; }
};
int progress(void *arg, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
{
    return static_cast<Session *>(arg)->cancelled();
}
size_t body(char *data, size_t size, size_t count, void *arg)
{
    auto &output = *static_cast<std::string *>(arg);
    size_t n = size * count;
    if(output.size() + n > message_limit) return 0;
    output.append(data, n);
    return n;
}
void options(CURL *curl, Session &session)
{
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, 3000L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 5000L);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, progress);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &session);
}
bool enqueue(Session &session, std::string text)
{
    std::lock_guard<std::mutex> lock(mutex);
    if(session.cancelled() || incoming.size() >= 256 || queued_bytes + text.size() > queue_limit) return false;
    queued_bytes += text.size();
    incoming.push_back({std::move(text), esp_timer_get_time()});
    return true;
}
bool send(CURL *curl, Session &session, const std::string &text)
{
    size_t offset = 0;
    int64_t start = esp_timer_get_time();
    while(offset < text.size() && !session.cancelled()) {
        size_t sent = 0;
        auto result = curl_ws_send(curl, text.data() + offset, text.size() - offset, &sent, 0, CURLWS_TEXT);
        offset += sent;
        if(result != CURLE_OK && result != CURLE_AGAIN) return false;
        if(esp_timer_get_time() - start > 3000000) return false;
        if(offset < text.size()) {
            curl_socket_t fd;
            curl_easy_getinfo(curl, CURLINFO_ACTIVESOCKET, &fd);
            pollfd p{fd, POLLOUT, 0}; ::poll(&p, 1, 50);
        }
    }
    return !session.cancelled();
}
void connection(const Config &cfg, Session &session)
{
    CURL *curl = curl_easy_init();
    if(!curl) return;
    options(curl, session);
    std::string url = "http://" + cfg.address + ":" + std::to_string(cfg.port) + "/signalk";
    std::string discovery;
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 3L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, body);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &discovery);
    auto result = curl_easy_perform(curl);
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    url = signalk_websocket_endpoint(discovery);
    if(result != CURLE_OK || status != 200 || url.empty() || session.cancelled()) {
        if(!session.cancelled()) fprintf(stderr, "Signal K discovery failed at %s:%d (HTTP %ld, %s)\n", cfg.address.c_str(), cfg.port, status, curl_easy_strerror(result));
        curl_easy_cleanup(curl);
        return;
    }
    curl_easy_reset(curl);
    options(curl, session);
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_CONNECT_ONLY, 2L);
    curl_slist *headers = nullptr;
    if(!cfg.token.empty()) {
        headers = curl_slist_append(headers, ("Authorization: Bearer " + cfg.token).c_str());
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    }
    result = curl_easy_perform(curl);
    if(result == CURLE_OK && !session.cancelled() && enqueue(session, "") && send(curl, session, signalk_subscription())) {
        fprintf(stderr, "Signal K connected to %s:%d\n", cfg.address.c_str(), cfg.port);
        std::string message;
        curl_socket_t fd;
        curl_easy_getinfo(curl, CURLINFO_ACTIVESOCKET, &fd);
        while(!session.cancelled()) {
            char buf[4096]; size_t received = 0;
            const curl_ws_frame *meta = nullptr;
            result = curl_ws_recv(curl, buf, sizeof buf, &received, &meta);
            if(result == CURLE_AGAIN) {
                pollfd p{fd, POLLIN, 0}; ::poll(&p, 1, 50);
                continue;
            }
            if(result != CURLE_OK || !meta || (meta->flags & CURLWS_CLOSE)) break;
            // libcurl responds to WebSocket ping frames. Do not append control
            // frames (or binary frames) to a fragmented JSON text message.
            if(!(meta->flags & CURLWS_TEXT)) continue;
            if(message.size() + received > message_limit) break;
            message.append(buf, received);
            if(meta->bytesleft || (meta->flags & CURLWS_CONT)) continue;
            // Primus also has an application-level heartbeat on older servers.
            if(message.compare(0, 15, "\"primus::ping::") == 0) {
                message.replace(9, 4, "pong");
                if(!send(curl, session, message)) break;
            } else if(!enqueue(session, std::move(message))) break;
            message.clear();
        }
        if(!session.cancelled()) fprintf(stderr, "Signal K disconnected; retrying\n");
    } else if(!session.cancelled()) fprintf(stderr, "Signal K WebSocket failed: %s\n", curl_easy_strerror(result));
    curl_easy_cleanup(curl);
    curl_slist_free_all(headers);
}
void run()
{
    if(curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) return;
    while(!stopping) {
        Config current;
        Session session;
        {
            std::unique_lock<std::mutex> lock(mutex);
            wake.wait(lock, [] { return stopping || config.enabled; });
            if(stopping) break;
            current = config; session.version = generation;
        }
        connection(current, session);
        std::unique_lock<std::mutex> lock(mutex);
        wake.wait_for(lock, std::chrono::seconds(3), [&] { return session.cancelled(); });
    }
    curl_global_cleanup();
}
}

void signalk_poll()
{
    Config desired{settings.signalk_addr, settings.signalk_token, settings.signalk_port,
        wireless_network_available() && settings.input_signalk && !settings.signalk_addr.empty()};
    {
        std::lock_guard<std::mutex> lock(mutex);
        if(!(desired == config)) {
            config = desired; ++generation;
            incoming.clear(); queued_bytes = 0; decoder.reset();
            wake.notify_all();
        }
    }
    if(desired.enabled && !worker.joinable()) worker = std::thread(run);
    for(int i = 0; i < 16; ++i) {
        Message msg;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if(incoming.empty()) break;
            msg = std::move(incoming.front()); incoming.pop_front();
            queued_bytes -= msg.text.size();
        }
        if(esp_timer_get_time() - msg.received > 5000000) {
            std::lock_guard<std::mutex> lock(mutex);
            ++generation; incoming.clear(); queued_bytes = 0; decoder.reset();
            wake.notify_all();
            break;
        }
        if(msg.text.empty()) decoder.reset();
        else decoder.parse(msg.text, msg.received);
    }
}
void linux_signalk_shutdown()
{
    stopping = true; wake.notify_all();
    if(worker.joinable()) worker.join();
}
void signalk_subscribe() {} // All supported instrument paths are subscribed on connect.
void signalk_send(std::string, float) {} // Linux has no physical sensors to publish yet.
