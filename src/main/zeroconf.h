/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#pragma once
#include <cstdint>

enum class MdnsService { pypilot, signalk };
struct MdnsDiscovery {
    MdnsService service;
    char address[16]; // Shared sockets currently use IPv4.
    uint16_t port;
};

void mdns_setup();
void mdns_poll();
void mdns_shutdown();
// Called only from the application thread, never from discovery callbacks.
void mdns_apply_result(const MdnsDiscovery &result);
extern int signalk_discovered;
extern int pypilot_discovered;
