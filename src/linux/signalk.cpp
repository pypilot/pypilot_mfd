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
    std::string address, token, client_id, access_url;
    int port = 0;
    bool input = false, output = false;
    unsigned sources = 1;
    bool enabled = false;
    bool operator==(const Config &other) const = default;
};
struct Message { std::string text; int64_t received; };
std::mutex mutex;
std::condition_variable wake;
std::thread worker;
std::atomic<bool> stopping{false};
std::atomic<unsigned> generation{0};
std::atomic<bool> reset_access{false};
Config config;
std::deque<Message> incoming;
size_t queued_bytes = 0;
SignalKDecoder decoder;
SignalKOutput outgoing;
std::string output_status = "Disabled";
struct AuthChange { unsigned version; bool token; std::string value; };
std::deque<AuthChange> auth_changes;
struct AccessState { int64_t last = -5000000; bool denied = false; };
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
void set_status(Session &session, const std::string &text)
{
    std::lock_guard<std::mutex> lock(mutex);
    if(!session.cancelled()) output_status = text;
}
void auth_change(Session &session, bool token, std::string value)
{
    std::lock_guard<std::mutex> lock(mutex);
    if(!session.cancelled() && auth_changes.size() < 8)
        auth_changes.push_back({session.version, token, std::move(value)});
}

bool authorize(const Config &cfg, Session &session, AccessState &access)
{
    if(reset_access.exchange(false)) access = AccessState{};
    if(!cfg.output) return false;
    if(!cfg.token.empty()) {
        set_status(session, "Output authorized");
        return true;
    }
    if(access.denied || esp_timer_get_time() - access.last < 5000000) return false;
    access.last = esp_timer_get_time();
    bool posting = cfg.access_url.empty();
    std::string url = "http://" + cfg.address + ":" + std::to_string(cfg.port) +
        (posting ? "/signalk/v1/access/requests" : cfg.access_url);
    std::string request = signalk_access_request(cfg.client_id), response;
    CURL *curl = curl_easy_init();
    if(!curl) return false;
    options(curl, session);
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, body);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
    curl_slist *headers = nullptr;
    if(posting) {
        headers = curl_slist_append(headers, "Content-Type: application/json");
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, request.c_str());
    }
    auto result = curl_easy_perform(curl);
    long code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_cleanup(curl); curl_slist_free_all(headers);
    if(session.cancelled()) return false;
    if(result != CURLE_OK) { set_status(session, "Access request failed; retrying"); return false; }
    if(posting && code == 404) {
        // Signal K Node returns 404 when device security is disabled.
        auth_change(session, true, "none");
        return false;
    }
    if(!posting && code == 404) {
        auth_change(session, false, ""); // Server restarted and forgot the request.
        return false;
    }
    auto reply = signalk_access_reply(response);
    if((code == 200 || code == 202 || code == 400) && reply.state == SignalKAccessReply::pending) {
        if(posting && !reply.href.empty()) auth_change(session, false, reply.href);
        set_status(session, "Awaiting access approval");
    } else if(code == 200 && reply.state == SignalKAccessReply::approved) {
        auth_change(session, true, reply.token);
        set_status(session, "Access approved; connecting");
    } else if(reply.state == SignalKAccessReply::denied || code == 403) {
        access.denied = true;
        auth_change(session, false, "");
        set_status(session, "Access denied; turn Output off and on to retry");
    } else set_status(session, "Access request failed; retrying");
    return false;
}

void connection(const Config &cfg, Session &session, AccessState &access)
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
    bool authorized = authorize(cfg, session, access);
    if(session.cancelled() || (!cfg.input && !authorized)) { curl_easy_cleanup(curl); return; }
    curl_easy_reset(curl);
    options(curl, session);
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_CONNECT_ONLY, 2L);
    curl_slist *headers = nullptr;
    if(!cfg.token.empty() && cfg.token != "none") {
        headers = curl_slist_append(headers, ("Authorization: Bearer " + cfg.token).c_str());
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    }
    result = curl_easy_perform(curl);
    if(result == CURLE_OK && !session.cancelled() && enqueue(session, "") && (!cfg.input || send(curl, session, signalk_subscription()))) {
        fprintf(stderr, "Signal K connected to %s:%d\n", cfg.address.c_str(), cfg.port);
        std::string message;
        int64_t last_output = 0;
        curl_socket_t fd;
        curl_easy_getinfo(curl, CURLINFO_ACTIVESOCKET, &fd);
        while(!session.cancelled()) {
            authorized = authorize(cfg, session, access);
            int64_t now = esp_timer_get_time();
            if(authorized && now - last_output >= 200000) {
                last_output = now;
                std::string delta;
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    if(!session.cancelled()) delta = outgoing.take("pypilot_mfd", now);
                }
                if(!delta.empty() && !send(curl, session, delta)) break;
            }
            char buf[4096]; size_t received = 0;
            // Older WebSocket-capable curl headers use a mutable frame pointer.
            decltype(curl_ws_meta(curl)) meta = nullptr;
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
            } else if(cfg.input && !enqueue(session, std::move(message))) break;
            message.clear();
        }
        if(!session.cancelled()) fprintf(stderr, "Signal K disconnected; retrying\n");
    } else if(!session.cancelled()) {
        long code = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
        if((code == 401 || code == 403) && !cfg.token.empty()) {
            auth_change(session, true, "");
            access.last = -5000000;
            set_status(session, "Access expired; requesting approval");
        }
        fprintf(stderr, "Signal K WebSocket failed: %s\n", curl_easy_strerror(result));
    }
    curl_easy_cleanup(curl);
    curl_slist_free_all(headers);
}
void run()
{
    if(curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) return;
    AccessState access;
    Config previous;
    while(!stopping) {
        Config current;
        Session session;
        {
            std::unique_lock<std::mutex> lock(mutex);
            wake.wait(lock, [] { return stopping || config.enabled; });
            if(stopping) break;
            current = config; session.version = generation;
        }
        if(current.address != previous.address || current.port != previous.port ||
           (current.output && !previous.output)) access = AccessState{};
        previous = current;
        connection(current, session, access);
        std::unique_lock<std::mutex> lock(mutex);
        wake.wait_for(lock, std::chrono::seconds(3), [&] { return session.cancelled(); });
    }
    curl_global_cleanup();
}
}

void signalk_poll()
{
    static bool token_loaded = false;
    static std::string disk_token;
    static int64_t retry_token_save;
    if(!token_loaded) {
        disk_token = signalk_load_token();
        // A legacy settings.json token is migrated on the first successful save.
        if(!disk_token.empty()) settings.signalk_token = disk_token;
        token_loaded = true;
    }
    bool store = false;
    {
        std::lock_guard<std::mutex> lock(mutex);
        while(!auth_changes.empty()) {
            auto change = std::move(auth_changes.front()); auth_changes.pop_front();
            if(change.version != generation) continue;
            if(change.token) {
                settings.signalk_token = change.value;
                settings.signalk_access_url.clear();
            } else settings.signalk_access_url = change.value;
            store = true;
        }
    }
    const std::string server = settings.signalk_addr + ":" + std::to_string(settings.signalk_port);
    if(!settings.signalk_addr.empty() && (settings.output_signalk || !settings.signalk_token.empty())) {
        if(!settings.signalk_auth_server.empty() && settings.signalk_auth_server != server) {
            settings.signalk_token.clear(); settings.signalk_access_url.clear();
        }
        if(settings.signalk_auth_server != server) { settings.signalk_auth_server = server; store = true; }
        if(settings.output_signalk && settings.signalk_client_id.empty()) {
            settings.signalk_client_id = signalk_client_uuid(); store = true;
        }
    }
    if(settings.signalk_token != disk_token && esp_timer_get_time() >= retry_token_save) {
        if(signalk_store_token(settings.signalk_token)) disk_token = settings.signalk_token;
        else {
            fprintf(stderr, "Signal K: could not store signalk-token\n");
            retry_token_save = esp_timer_get_time() + 5000000;
        }
    }
    if(store) settings_store();
    Config desired{settings.signalk_addr, settings.signalk_token, settings.signalk_client_id,
        settings.signalk_access_url, settings.signalk_port, settings.input_signalk, settings.output_signalk,
        settings.output_signalk_sources,
        wireless_network_available() && (settings.input_signalk || settings.output_signalk) && !settings.signalk_addr.empty()};
    {
        std::lock_guard<std::mutex> lock(mutex);
        if(!(desired == config)) {
            if(desired.output != config.output) reset_access = true;
            config = desired; ++generation;
            incoming.clear(); queued_bytes = 0; decoder.reset(); outgoing.clear();
            if(!desired.output) output_status = "Disabled";
            else if(!desired.enabled) output_status = "Waiting for Signal K server";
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
        else if(settings.input_signalk) decoder.parse(msg.text, msg.received);
    }
}
void linux_signalk_shutdown()
{
    stopping = true; wake.notify_all();
    if(worker.joinable()) worker.join();
}
void signalk_subscribe() {} // All supported instrument paths are subscribed on connect.
void signalk_send(std::string key, float value)
{
    if(!output_source_enabled(settings.output_signalk, settings.output_signalk_sources, OutputSource::wireless)) return;
    std::lock_guard<std::mutex> lock(mutex);
    outgoing.put(key, value, esp_timer_get_time());
}
void signalk_send_instrument(int item, float value, OutputSource origin)
{
    if(!output_source_enabled(settings.output_signalk, settings.output_signalk_sources & local_output_sources, origin)) return;
    std::lock_guard<std::mutex> lock(mutex);
    outgoing.instrument(item, value, esp_timer_get_time());
}
std::string signalk_output_status()
{
    std::lock_guard<std::mutex> lock(mutex);
    return output_status;
}
