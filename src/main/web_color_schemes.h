/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#pragma once
#include <string>
std::string web_color_schemes_receive(const std::string &message);
#ifndef __linux__
#include <esp_http_server.h>
void web_color_schemes_register(httpd_handle_t server);
#endif
