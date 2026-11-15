/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include <string>
#include "platform.h"
#include "settings.h"
#include "display.h"
#include "wireless.h"
#include "accel.h"
#include "web.h"
#include "pypilot_client.h"
#include "signalk.h"
#include "zeroconf.h"

bool wifi_connected = false;
uint64_t espnow_message_count, espnow_message_bytes, wireless_rx_bytes, wireless_tx_bytes;
int signalk_discovered, pypilot_discovered;

void wireless_setup() {}
void wireless_poll() {}
void wireless_program_channel() {}
bool wireless_unlock_channel(const std::string &) { return false; }
void wireless_scan() { puts("Wi-Fi is not available in the Linux client"); }
void wireless_toggle_mode() { puts("Wi-Fi is not available in the Linux client"); }
void accel_setup() {}
void accel_read() {
    // No accelerometer: honor manual rotation, default auto-rotation to zero.
    display_set_mirror_rotation(0);
}
void mdns_setup() {}
void mdns_analyze_results(mdns_result_t *) {}
void find_mdns_service(const char *, const char *) {}
extern "C" void dhcp_set_captiveportal_url() {}
void web_setup() {}
void web_poll() {}
void web_update_wifi_networks() {}
void web_clear_websockets() {}
void pypilot_client_strobe() {}
void pypilot_client_poll() {}
void pypilot_watch(std::string) {}
std::string pypilot_client_value(std::string, int) { return ""; }
void signalk_poll() {}
void signalk_send(std::string, float) {}
void signalk_subscribe() {}
