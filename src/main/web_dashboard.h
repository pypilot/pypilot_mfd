/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#pragma once
#include <cstdint>
#include <string>
#include <vector>
struct dashboard_response {
    int status;
    std::string body;
};
struct dashboard_message {
    uint64_t client;
    std::string body;
};
void web_dashboard_setup();
dashboard_response web_dashboard_get(const std::string &uri);
std::string web_dashboard_open(uint64_t client);
void web_dashboard_close(uint64_t client);
std::string web_dashboard_receive(uint64_t client, const std::string &message);
std::vector<dashboard_message> web_dashboard_poll();
#ifndef __linux__
#include <esp_http_server.h>
void web_dashboard_register(httpd_handle_t server);
void web_dashboard_esp_poll();
#endif
