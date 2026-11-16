/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include <atomic>

#include "rapidjson/document.h"
#include "rapidjson/writer.h"
#include "rapidjson/stringbuffer.h"

#include <HTTPClient.h>

#include "esp_websocket_client.h"
#include "esp_transport.h"
#include "esp_transport_tcp.h"
#include "esp_transport_ssl.h"
#include "esp_transport_ws.h"

#include "signalk.h"
#include "signalk_protocol.h"
#include "settings.h"
#include "display.h"
#include "zeroconf.h"
#include "utils.h"
#include "history.h"
#include "wireless.h"

#pragma GCC diagnostic ignored "-Wmissing-field-initializers"

static std::string ws_url, output_status = "Disabled";
static bool access_denied;
static std::atomic<bool> disconnected{false};
static std::atomic<bool> access_expired{false};
static SignalKOutput output;

esp_websocket_client_handle_t ws_h;

static SignalKDecoder decoder;
static bool signalk_parse(const std::string &line)
{
    return decoder.parse(line, esp_timer_get_time());
}

void signalk_subscribe()
{
    if(!ws_h || !esp_websocket_client_is_connected(ws_h)) return;
    const char *unsubscribe = "{\"context\":\"*\",\"unsubscribe\":[{\"path\":\"*\"}]}";
    esp_websocket_client_send_text(ws_h, unsubscribe, strlen(unsubscribe), portMAX_DELAY);
    if(settings.input_signalk) {
        std::string request = signalk_subscription();
        esp_websocket_client_send_text(ws_h, request.c_str(), request.size(), portMAX_DELAY);
    }
}

static void signalk_disconnect()
{
    if(!ws_h)
        return;
    esp_websocket_client_stop(ws_h);
    esp_websocket_client_destroy(ws_h);
    ws_h = 0;
    decoder.reset();
    disconnected = false;
}

static void request_access()
{
    if(access_denied || !settings.signalk_token.empty()) return;
    uint64_t now = esp_timer_get_time();
    static uint64_t last;
    if(last && now - last < 5000000ULL) return;
    last = now;
    bool posting = settings.signalk_access_url.empty();
    HTTPClient client;
    client.setConnectTimeout(1000);
    client.setTimeout(1000);
    client.begin(settings.signalk_addr.c_str(), settings.signalk_port,
                 posting ? "/signalk/v1/access/requests" : settings.signalk_access_url.c_str());
    int code;
    if(posting) {
        client.addHeader("Content-Type", "application/json");
        std::string request = signalk_access_request(settings.signalk_client_id);
        code = client.POST(String(request.c_str()));
    } else code = client.GET();
    std::string body = client.getString().c_str();
    client.end();
    if(posting && code == 404) {
        settings.signalk_token = "none";
        signalk_disconnect();
    } else if(!posting && code == 404) {
        settings.signalk_access_url.clear();
        settings_store();
    } else {
        auto reply = signalk_access_reply(body);
        if((code == 200 || code == 202 || code == 400) && reply.state == SignalKAccessReply::pending) {
            if(posting && !reply.href.empty()) {
                settings.signalk_access_url = reply.href;
                settings_store();
            }
            output_status = "Awaiting access approval";
        } else if(code == 200 && reply.state == SignalKAccessReply::approved) {
            settings.signalk_token = reply.token;
            settings.signalk_access_url.clear();
            settings_store();
            signalk_disconnect();
        } else if(reply.state == SignalKAccessReply::denied || code == 403) {
            access_denied = true;
            settings.signalk_access_url.clear();
            settings_store();
            output_status = "Access denied; turn Output off and on to retry";
        } else output_status = "Access request failed; retrying";
    }
}

std::string websocket_buffer;
static void websocket_event_handler(void *handler_args, esp_event_base_t base, int32_t event_id, void *event_data)
{
    switch (event_id) {
    case WEBSOCKET_EVENT_CONNECTED:
        printf("WEBSOCKET_EVENT_CONNECTED\n");
#ifdef CONFIG_IDF_TARGET_ESP32S3
        signalk_subscribe();
#endif
        break;
    case WEBSOCKET_EVENT_DISCONNECTED:
        printf("WEBSOCKET_EVENT_DISCONNECTED\n");
        disconnected = true;
        break;
    case WEBSOCKET_EVENT_DATA:
    {
        if(!settings.input_signalk)
            break;
#ifdef CONFIG_IDF_TARGET_ESP32S3
        esp_websocket_event_data_t *data = (esp_websocket_event_data_t *)event_data;
        /*
        println("WEBSOCKET_EVENT_DATA");
        printf("Received opcode=%d", data->op_code);
        printf("Received=%.*s", data->data_len, (char *)data->data_ptr);
        printf("Total payload length=%d, data_len=%d, current payload offset=%d\r\n", data->payload_len, data->data_len, data->payload_offset);
        */
        char d[data->data_len+1];
        memcpy(d, data->data_ptr, data->data_len);
        d[data->data_len] = '\0';
        websocket_buffer += d;
        int c = 0;
        for(int i=0; i<websocket_buffer.length(); i++) {
            if(websocket_buffer[i] == '{')
                c++;
            else if(websocket_buffer[i] == '}')
                c--;
        }
        if(c == 0) {
            if(!signalk_parse(websocket_buffer))
                printf("signalk failed to parse websocket data %s\n", websocket_buffer.c_str());
            websocket_buffer = "";
        } else if(websocket_buffer.length() > 4096)
            websocket_buffer = "";
        else if((websocket_buffer.length() == 0) == (d[0] == '{'))
            websocket_buffer += d;
#endif
    } break;
    case WEBSOCKET_EVENT_ERROR:
    {
        auto *data = static_cast<esp_websocket_event_data_t *>(event_data);
        int code = data ? data->error_handle.esp_ws_handshake_status_code : 0;
        if(code == 401 || code == 403) access_expired = true;
        printf("WEBSOCKET_EVENT_ERROR");
        break;
    }
    }
}

static uint64_t signalk_connect_time;
static std::string headerstring;
static void signalk_connect()
{
    uint64_t t0 = esp_timer_get_time();
    if(t0-signalk_connect_time < 10000000ULL)
        return;
    signalk_connect_time = t0;

    HTTPClient client;
    client.begin(settings.signalk_addr.c_str(), settings.signalk_port, "/signalk");

    int httpResponseCode = client.GET();
    std::string payload;
    if (httpResponseCode>0) {
        printf("signalk HTTP Response code: %d", httpResponseCode);
        payload = client.getString().c_str();
        printf(" :%s\n", payload.c_str());
        client.end();
    } else {
        printf("signalk Error code: %d\n", httpResponseCode);
        client.end();
        return;
    }

    rapidjson::Document s;
    if(s.Parse(payload.c_str()).HasParseError()) {
        printf("signalk failed to parse %s\n", payload.c_str());
        return;
    }

    if(!s.IsObject() || !s.HasMember("endpoints")) {
        printf("signalk payload hs no endpoints\n");
        return;
    }

    const rapidjson::Value &endpoints = s["endpoints"];
    if(!endpoints.IsObject() || !endpoints.HasMember("v1")) {
        printf("signalk no v1 endpoints\n");
        return;
    }

    const rapidjson::Value &v1 = s["v1"];
    if(!v1.IsObject() || !v1.HasMember("signalk-ws")) {
        printf("signalk v1 no signalk-ws url\n");
        return;
    }

    ws_url = signalk_websocket_endpoint(payload);

    if(ws_url.empty()) {
        printf("signlk ws_url empty\n");
        return;
    }

    //ws_url += "?subscribe=none";
    esp_websocket_client_config_t ws_cfg = {0};
    ws_cfg.uri = ws_url.c_str();
    //ws_cfg.uri = "ws://10.10.10.1:3000/signalk/v1/stream";
    //ws_cfg.uri = "ws://10.10.10.66:12345/signalk/v1/stream";

    if(!settings.signalk_token.empty() && settings.signalk_token != "none") {
        headerstring = "Authorization: Bearer ";
        headerstring += settings.signalk_token;
        headerstring += "\r\n";
        ws_cfg.headers = (char*)headerstring.c_str();
    }
    
    // connect
    printf("Connecting to %s...\n", ws_cfg.uri);

    ws_h = esp_websocket_client_init(&ws_cfg);
    if(!ws_h) {
        printf("signalk websock failed to connect\n");
        return;
    }
    esp_websocket_register_events(ws_h, WEBSOCKET_EVENT_ANY, websocket_event_handler, (void *)ws_h);
    esp_websocket_client_start(ws_h);
    printf("signalk web sock complete\n");
}

void signalk_send(std::string key, float value)
{
    if(output_source_enabled(settings.output_signalk, settings.output_signalk_sources, OutputSource::wireless))
        output.put(key, value, esp_timer_get_time());
}

void signalk_send_instrument(int item, float value, OutputSource origin)
{
    if(output_source_enabled(settings.output_signalk, settings.output_signalk_sources & local_output_sources, origin))
        output.instrument(item, value, esp_timer_get_time());
}

std::string signalk_output_status() { return output_status; }

void signalk_poll()
{
    static bool token_loaded, previous_output, previous_input;
    static int previous_sources = -1;
    static std::string disk_token, server;
    static uint64_t retry_token_save;
    if(!token_loaded) {
        disk_token = signalk_load_token();
        if(!disk_token.empty()) settings.signalk_token = disk_token;
        token_loaded = true;
    }
    bool store = false;
    if(access_expired.exchange(false) && !settings.signalk_token.empty()) {
        signalk_disconnect();
        settings.signalk_token.clear(); settings.signalk_access_url.clear();
        access_denied = false;
        store = true;
    }
    std::string desired_server = settings.signalk_addr + ":" + int_to_str(settings.signalk_port);
    if(server != desired_server) {
        signalk_disconnect(); output.clear();
        server = desired_server;
        signalk_connect_time = 0;
        access_denied = false;
    }
    if(settings.output_signalk != previous_output) {
        access_denied = false; output.clear();
        previous_output = settings.output_signalk;
    }
    if(settings.output_signalk_sources != previous_sources) {
        output.clear();
        previous_sources = settings.output_signalk_sources;
    }
    if(!settings.signalk_addr.empty() && (settings.output_signalk || !settings.signalk_token.empty())) {
        if(!settings.signalk_auth_server.empty() && settings.signalk_auth_server != server) {
            settings.signalk_token.clear(); settings.signalk_access_url.clear();
        }
        if(settings.signalk_auth_server != server) { settings.signalk_auth_server = server; store = true; }
        if(settings.output_signalk && settings.signalk_client_id.empty()) {
            settings.signalk_client_id = signalk_client_uuid(); store = true;
        }
    }
    if(store) settings_store();
    if(disconnected) signalk_disconnect(); // Never destroy a client in its event callback.
    if(!wireless_network_available() || (!settings.input_signalk && !settings.output_signalk) || settings.signalk_addr.empty()) {
        signalk_disconnect(); output.clear();
        output_status = settings.output_signalk ? "Waiting for Signal K server" : "Disabled";
        return;
    }
    if(settings.output_signalk) request_access();
    else output_status = "Disabled";
    if(settings.signalk_token != disk_token && esp_timer_get_time() >= retry_token_save) {
        if(signalk_store_token(settings.signalk_token)) disk_token = settings.signalk_token;
        else {
            printf("Signal K: could not store signalk-token\n");
            retry_token_save = esp_timer_get_time() + 5000000;
        }
    }
    if(!ws_h) { signalk_connect(); return; }
    if(!esp_websocket_client_is_connected(ws_h)) return;
    if(settings.input_signalk != previous_input) {
        previous_input = settings.input_signalk;
        signalk_subscribe();
    }
    if(!settings.output_signalk || settings.signalk_token.empty()) return;
    output_status = "Output authorized";
    static uint64_t last_output;
    uint64_t now = esp_timer_get_time();
    if(now - last_output < 200000) return;
    last_output = now;
    std::string delta = output.take("pypilot_mfd", now);
    if(!delta.empty()) esp_websocket_client_send_text(ws_h, delta.c_str(), delta.size(), pdMS_TO_TICKS(100));
}
