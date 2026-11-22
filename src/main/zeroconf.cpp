/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include <string>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include "settings.h"
#include "zeroconf.h"
#include "wireless.h"

int signalk_discovered;
int pypilot_discovered;

void mdns_apply_result(const MdnsDiscovery &result)
{
    if(!result.address[0] || !result.port) return;
    bool changed = false;
    if(result.service == MdnsService::pypilot) {
        if(pypilot_discovered == 2) return;
        changed = settings.pypilot_addr != result.address;
        settings.pypilot_addr = result.address;
        pypilot_discovered = 2;
        printf("Found pypilot %s:%u\n", result.address, unsigned(result.port));
    } else {
#ifdef CONFIG_IDF_TARGET_ESP32S3
        if(signalk_discovered == 2) return;
        changed = settings.signalk_addr != result.address || settings.signalk_port != result.port;
        settings.signalk_addr = result.address;
        settings.signalk_port = result.port;
        signalk_discovered = 2;
        printf("Found signalk server %s:%u\n", result.address, unsigned(result.port));
#else
        return;
#endif
    }
    if(changed) settings_store();
}

#ifndef __linux__
#include <mdns.h>
#include <esp_log.h>
#include <lwip/inet.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/queue.h>

static QueueHandle_t requests, discoveries;

static void find_service(MdnsService service)
{
    const char *name = service == MdnsService::pypilot ? "_pypilot" : "_http";
    mdns_result_t *results = nullptr;
    if(mdns_query_ptr(name, "_tcp", 3000, 20, &results) != ESP_OK) return;
    for(auto *r = results; r; r = r->next) {
        bool match = service == MdnsService::pypilot;
        for(size_t i = 0; !match && i < r->txt_count; i++)
            match = r->txt[i].key && r->txt[i].value &&
                    !strcmp(r->txt[i].key, "swname") && !strcmp(r->txt[i].value, "signalk-server");
        if(!match) continue;
        for(auto *a = r->addr; a; a = a->next) {
            if(a->addr.type != IPADDR_TYPE_V4) continue;
            MdnsDiscovery found{};
            found.service = service;
            found.port = r->port;
            snprintf(found.address, sizeof found.address, IPSTR, IP2STR(&a->addr.u_addr.ip4));
            xQueueSend(discoveries, &found, 0);
            break;
        }
    }
    mdns_query_results_free(results);
}

static void query_mdns_task(void *)
{
    for(;;) {
        unsigned mask = 0;
        if(xQueuePeek(requests, &mask, portMAX_DELAY) == pdTRUE) {
            if(mask & 1) find_service(MdnsService::pypilot);
#ifdef CONFIG_IDF_TARGET_ESP32S3
            if(mask & 2) find_service(MdnsService::signalk);
#endif
        }
        vTaskDelay(pdMS_TO_TICKS(10000));
    }
}

void mdns_poll()
{
    if(!requests || !discoveries) return;
    MdnsDiscovery result;
    while(xQueueReceive(discoveries, &result, 0) == pdTRUE)
        mdns_apply_result(result);
    unsigned mask = 0;
    if(wireless_network_available()) {
        if(pypilot_discovered <= int(
#ifdef CONFIG_IDF_TARGET_ESP32S3
                                    settings.input_pypilot || settings.input_nmea_pypilot ||
#endif
                                    settings.output_nmea_pypilot)) {
            mask |= 1;
        }
#ifdef CONFIG_IDF_TARGET_ESP32S3
        if(signalk_discovered <= int(settings.input_nmea_signalk || settings.output_nmea_signalk ||
                                    settings.input_signalk || settings.output_signalk)) {
            mask |= 2;
        }
#endif
    }
    xQueueOverwrite(requests, &mask);
}

void mdns_setup()
{
    ESP_ERROR_CHECK(mdns_init());
#ifdef CONFIG_IDF_TARGET_ESP32S3
    ESP_ERROR_CHECK(mdns_hostname_set("pypilot_mfd"));
#else
    ESP_ERROR_CHECK(mdns_hostname_set("wind_receiver"));
#endif
    requests = xQueueCreate(1, sizeof(unsigned));
    discoveries = xQueueCreate(8, sizeof(MdnsDiscovery));
    if(!requests || !discoveries) {
        if(requests) vQueueDelete(requests);
        if(discoveries) vQueueDelete(discoveries);
        requests = discoveries = nullptr;
        printf("Cannot allocate mDNS queues\n");
        return;
    }
    mdns_poll();
    if(xTaskCreate(query_mdns_task, "mdns_thread", 2048, nullptr, tskIDLE_PRIORITY, nullptr) != pdPASS) {
        vQueueDelete(requests); vQueueDelete(discoveries);
        requests = discoveries = nullptr;
        printf("Cannot start mDNS task\n");
    }
    if(mdns_service_add(nullptr, "http", "tcp", 80, nullptr, 0))
        printf("Error starting mDNS\n");
}
void mdns_shutdown() {}
#endif
