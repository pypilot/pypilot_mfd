/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@proton.me>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include <cmath>
#include <unordered_set>

#include <esp_log.h>

#include <esp_wifi.h>
#include <esp_transport.h>
#include <esp_transport_tcp.h>
#include <esp_transport_ssl.h>
#include <esp_transport_ws.h>
#include <esp_ota_ops.h>
#include <esp_http_server.h>

#include <rapidjson/document.h>
#include <rapidjson/prettywriter.h>
#include <rapidjson/stringbuffer.h>

#include "settings.h"
#ifdef CONFIG_IDF_TARGET_ESP32S3
#include "usb_host_serial.h"
#endif
#include "display.h"
#include "sensors.h"
#include "serial.h"
#include "wireless.h"
#include "web_app.h"
#ifdef CONFIG_IDF_TARGET_ESP32S3
#include "web_dashboard.h"
#include "web_color_schemes.h"
#endif
#include <unistd.h>
#include <mutex>
#include "utils.h"
#include "zeroconf.h"

#define TAG "web"

static httpd_handle_t server;
static std::unordered_set<int> ws_clients, ws_data_clients;
// The HTTP task registers/closes sockets while the application broadcasts.
static std::recursive_mutex ws_clients_mutex;
static uint64_t last_wifi_network_time;
static std::string wifi_networks_json = "{}";

static std::string get_ip() {
    esp_netif_t *netif = esp_netif_get_handle_from_ifkey(settings.wifi_mode == "ap"
                                                         ? "WIFI_AP_DEF" : "WIFI_STA_DEF");
    esp_netif_ip_info_t ip;
    if (esp_netif_get_ip_info(netif, &ip) == ESP_OK) {
        //printf("IP: " IPSTR "\n", IP2STR(&ip.ip));
        //printf("Gateway: " IPSTR "\n", IP2STR(&ip.gw));
        //        printf("Netmask: " IPSTR "\n", IP2STR(&ip.netmask));
        char ips[16];
        snprintf(ips, sizeof ips, IPSTR, IP2STR(&ip.ip));
        return ips;
    }
    return "<unknown>";
}

static esp_err_t send_ws(int fd, const char *msg) {
    httpd_ws_frame_t frame = {
        .final = true,
        .fragmented = false,
        .type = HTTPD_WS_TYPE_TEXT,
        .payload = (uint8_t *)msg,
        .len = strlen(msg),
    };

    ESP_LOGI(TAG, "send_ws %d len=%d", fd, frame.len);
    return httpd_ws_send_frame_async(server, fd, &frame);
}

static void ws_add_client(std::unordered_set<int> &clients, int fd)
{
    if(clients.size() > 10) {
        ESP_LOGI(TAG, "Too many websocket clients");
        return;
    }

    if(send_ws(fd, web_settings_json().c_str()) != ESP_OK ||
       send_ws(fd, web_info_json(get_ip()).c_str()) != ESP_OK ||
       send_ws(fd, wifi_networks_json.c_str()) != ESP_OK)
        ESP_LOGW(TAG, "send to fd=%d failed", fd);
    else
        clients.insert(fd);
}

static void ws_broadcast_text(std::unordered_set<int> &clients, const char *msg)
{
    if (!msg)
        return;

    httpd_ws_frame_t frame = {
        .final = true,
        .fragmented = false,
        .type = HTTPD_WS_TYPE_TEXT,
        .payload = (uint8_t *)msg,
        .len = strlen(msg),
    };

    for (auto i = clients.begin(); i != clients.end();) {
        int fd = *i;
        if (fd < 0) {
            i = clients.erase(i);
            continue;
        }

        esp_err_t err = httpd_ws_send_frame_async(server, fd, &frame);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "send to fd=%d failed: %s", fd, esp_err_to_name(err));
            i = clients.erase(i);
        } else
            i++;
    }
}

static esp_err_t ws_handler(httpd_req_t *req)
{
    std::lock_guard<std::recursive_mutex> guard(ws_clients_mutex);
    std::unordered_set<int> *clients = reinterpret_cast<std::unordered_set<int>*>(req->user_ctx);

    int fd = httpd_req_to_sockfd(req);
    if (req->method == HTTP_GET) {
        ESP_LOGI(TAG, "websocket client");
        ws_add_client(*clients, fd);
        // action before ws handshake
        return ESP_OK;
    }

    httpd_ws_frame_t frame = {
            .final = true,
            .fragmented = false,
            .type = HTTPD_WS_TYPE_TEXT,
            .payload = NULL,
            .len = 0
    };

    esp_err_t err = httpd_ws_recv_frame(req, &frame, 0);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ws_recv_frame len failed: %s", esp_err_to_name(err));
        clients->erase(fd);
        return err;
    }

    if (frame.len <= 0) {
        ESP_LOGW(TAG, "websocket small frame? %d", frame.len);
        return ESP_OK;
    }

    if(frame.len > 1024) {
        ESP_LOGW(TAG, "websocket frame too big %d", frame.len);
        return ESP_OK;
    }
    
    if(clients == &ws_clients) {
        uint8_t buf[frame.len+1];
        frame.payload = buf;
        err = httpd_ws_recv_frame(req, &frame, frame.len);
        if (err != ESP_OK) {
            clients->erase(fd);
            return err;
        }

        buf[frame.len] = 0;
        ESP_LOGI(TAG, "recv from fd=%d: %s", fd, (char *)buf);

        std::string error;
        if(!web_apply_message(reinterpret_cast<char *>(buf), error))
            send_ws(fd, web_error_json(error).c_str());
    }
    return ESP_OK;
}

#ifdef CONFIG_IDF_TARGET_ESP32S3
static esp_err_t display_pages_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html");
    return httpd_resp_sendstr(req, web_display_pages_html().c_str());
}

static esp_err_t update_handler(httpd_req_t *req)
{
    char buf[4096];
    int remaining = req->content_len;
    int received;
    esp_err_t err;

    const esp_partition_t *update_partition = esp_ota_get_next_update_partition(NULL);
    if (!update_partition) {
        httpd_resp_set_status(req, "500 Internal Server Error");
        httpd_resp_sendstr(req, "No OTA partition available");
        return ESP_FAIL;
    }

    esp_ota_handle_t ota_handle;
    // TODO: set size to content_len?  saves erasing as much flash
    err = esp_ota_begin(update_partition, OTA_SIZE_UNKNOWN, &ota_handle);
    if (err != ESP_OK) {
        httpd_resp_set_status(req, "500 Internal Server Error");
        httpd_resp_sendstr(req, esp_err_to_name(err));
        return err;
    }

    while (remaining > 0) {
        received = httpd_req_recv(req, buf, std::min(remaining, (int)sizeof(buf)));
        if (received == HTTPD_SOCK_ERR_TIMEOUT)
            continue;

        if (received <= 0) {
            esp_ota_abort(ota_handle);
            httpd_resp_set_status(req, "500 Internal Server Error");
            httpd_resp_sendstr(req, "Receive failed");
            return ESP_FAIL;
        }

        err = esp_ota_write(ota_handle, buf, received);
        if (err != ESP_OK) {
            esp_ota_abort(ota_handle);
            httpd_resp_set_status(req, "500 Internal Server Error");
            httpd_resp_sendstr(req, esp_err_to_name(err));
            return err;
        }

        remaining -= received;
            
        vTaskDelay(pdMS_TO_TICKS(1)); // this is needed to avoid watchdog resets
    }

    err = esp_ota_end(ota_handle);
    if (err != ESP_OK) {
        httpd_resp_set_status(req, "500 Internal Server Error");
        httpd_resp_sendstr(req, esp_err_to_name(err));
        return err;
    }

    err = esp_ota_set_boot_partition(update_partition);
    if (err != ESP_OK) {
        httpd_resp_set_status(req, "500 Internal Server Error");
        httpd_resp_sendstr(req, esp_err_to_name(err));
        return err;
    }

    httpd_resp_set_type(req, "text/html");
    httpd_resp_sendstr(req, "<html><body><h1>Update success</h1><p>Rebooting...</p></body></html>");

    vTaskDelay(pdMS_TO_TICKS(1000));
    esp_restart();
    return ESP_OK;
}

#endif
static esp_err_t canonical_handler(httpd_req_t *req)
{
    // 1. Set the redirect status code (302 Found)
    httpd_resp_set_status(req, "302 Found");
    
    // 2. Add the Location header to your local IP or root page
    // Typically http://192.168.4 for ESP32 SoftAP
    httpd_resp_set_hdr(req, "Location", "/");
    
    // 3. Send an empty response to finalize
    return httpd_resp_send(req, NULL, 0);
}

static esp_err_t root_handler(httpd_req_t *req)
{
    WebAsset asset = web_asset(req->uri);
    if(!asset.data) {
        httpd_resp_set_status(req, "404 Not Found");
        return httpd_resp_sendstr(req, "file not found");
    }
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_set_type(req, asset.content_type);
    for(size_t off = 0; off < asset.size;) {
        size_t size = std::min(size_t(1024), asset.size - off);
        esp_err_t error = httpd_resp_send_chunk(req, asset.data + off, size);
        if(error != ESP_OK) return error;
        off += size;
    }
    return httpd_resp_send_chunk(req, NULL, 0);
}

void web_clear_websockets() {
    std::lock_guard<std::recursive_mutex> guard(ws_clients_mutex);
    ESP_LOGD(TAG, "clearing websockets");
    for (auto i = ws_clients.begin(); i != ws_clients.end();i++) {
        int fd = *i;
        httpd_sess_trigger_close(server, fd);
    }
    ws_clients.clear();
}

void web_setup() {
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.uri_match_fn = httpd_uri_match_wildcard;
    config.max_uri_handlers = 12;
    config.close_fn = [](httpd_handle_t, int fd) {
#ifdef CONFIG_IDF_TARGET_ESP32S3
        web_dashboard_close(fd);
#endif
        // Do not leave a legacy subscriber behind when this descriptor is
        // reused for a dashboard connection.
        std::lock_guard<std::recursive_mutex> guard(ws_clients_mutex);
        ws_clients.erase(fd); ws_data_clients.erase(fd);
        close(fd);
    };
    config.lru_purge_enable = true;

    ESP_LOGI(TAG, "Starting server on port %d", config.server_port);
    if (httpd_start(&server, &config) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start server");
        return;
    }
    
    ESP_LOGI(TAG, "Server started successfully, registering URI handlers...");

    static const httpd_uri_t ws = {
        .uri       = "/ws",
        .method    = (httpd_method_t)HTTP_GET,
        .handler   = ws_handler,
        .user_ctx  = &ws_clients,
        .is_websocket = true,
        .handle_ws_control_frames = false,
        .supported_subprotocol = NULL
    };
    httpd_register_uri_handler(server, &ws);

#ifdef CONFIG_IDF_TARGET_ESP32S3
    static const httpd_uri_t ws_data = {
        .uri       = "/ws_data",
        .method    = (httpd_method_t)HTTP_GET,
        .handler   = ws_handler,
        .user_ctx  = &ws_data_clients,
        .is_websocket = true,
        .handle_ws_control_frames = false,
        .supported_subprotocol = NULL
    };
    httpd_register_uri_handler(server, &ws_data);

    static const httpd_uri_t display_pages = {
        .uri       = "/display_pages",
        .method    = (httpd_method_t)HTTP_GET,
        .handler   = display_pages_handler,
        .user_ctx  = NULL,
        .is_websocket = false,
        .handle_ws_control_frames = false,
        .supported_subprotocol = NULL
    };
    httpd_register_uri_handler(server, &display_pages);

    static const httpd_uri_t update = {
        .uri       = "/update",
        .method    = (httpd_method_t)HTTP_POST,
        .handler   = update_handler,
        .user_ctx  = NULL,
        .is_websocket = false,
        .handle_ws_control_frames = false,
        .supported_subprotocol = NULL
    };
    httpd_register_uri_handler(server, &update);
#endif

    static const httpd_uri_t canonical = {
        .uri       = "/canonical.html",
        .method    = (httpd_method_t)HTTP_GET,
        .handler   = canonical_handler,
        .user_ctx  = NULL,
        .is_websocket = false,
        .handle_ws_control_frames = false,
        .supported_subprotocol = NULL
    };
    httpd_register_uri_handler(server, &canonical);
    
#ifdef CONFIG_IDF_TARGET_ESP32S3
    web_dashboard_register(server);
    web_color_schemes_register(server);
#endif
    static const httpd_uri_t root = {
        .uri       = "/*",
        .method    = (httpd_method_t)HTTP_GET,
        .handler   = root_handler,
        .user_ctx  = NULL,
        .is_websocket = false,
        .handle_ws_control_frames = false,
        .supported_subprotocol = NULL
    };
    httpd_register_uri_handler(server, &root);
}

void web_poll() {
#ifdef CONFIG_IDF_TARGET_ESP32S3
    web_dashboard_esp_poll();
#endif
    uint64_t t = esp_timer_get_time();

    static uint64_t last_sock_update;
    if(t - last_sock_update < 200000ULL)
        return;
    last_sock_update = t;
    std::lock_guard<std::recursive_mutex> guard(ws_clients_mutex);

    if(ws_clients.size())
    {
        std::string s = web_current_json();
        if(!s.empty())
            ws_broadcast_text(ws_clients, s.c_str());
    }

    static uint64_t last_client_update;
    if(t - last_client_update < 2000000ULL)
        return;

    last_client_update = t;

    if(ws_clients.size())
        ws_broadcast_text(ws_clients, web_sensors_json().c_str());

    if(last_wifi_network_time && t - last_wifi_network_time > 1000000ULL) {
        if(ws_clients.size())
            ws_broadcast_text(ws_clients, wifi_networks_json.c_str());
        last_wifi_network_time = 0;
    }
    
#ifdef CONFIG_IDF_TARGET_ESP32S3
    if(ws_data_clients.size())
        ws_broadcast_text(ws_data_clients, web_display_data_json().c_str());
#endif
}

void web_update_wifi_networks() {
    last_wifi_network_time = esp_timer_get_time();
}

void web_scan_complete(const std::vector<wifi_ap_record_t> &recs)
{
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
    
    writer.StartObject();
    writer.Key("wifi_networks");
    writer.StartArray();
    
    for (int i = 0; i < recs.size(); i++) {
        ESP_LOGI(TAG, "[%d] ssid=%s rssi=%d channel=%d auth=%d",
                 i, (char *)recs[i].ssid, recs[i].rssi, recs[i].primary, recs[i].authmode);
        writer.StartObject();
        writer.Key("ssid");
        writer.String((const char*)recs[i].ssid);
        writer.Key("rssi");
        writer.Int(recs[i].rssi);
        writer.Key("channel");
        writer.Int(recs[i].primary);
        writer.Key("encryption");
        writer.Int(recs[i].authmode);
        writer.EndObject();
    }
    writer.EndArray();
    writer.EndObject();
    wifi_networks_json = buffer.GetString();
}
