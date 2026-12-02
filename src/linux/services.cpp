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
void wireless_setup() { wifi_connected = host_options.network; }
void wireless_poll() { mdns_poll(); }
bool wireless_network_available() { return wifi_connected && !linux_service_idle; }
void wireless_program_channel() {}
bool wireless_unlock_channel(const std::string &) { return false; }
void wireless_scan() { puts("Wi-Fi is not available in the Linux client"); }
void wireless_toggle_mode() { puts("Wi-Fi is not available in the Linux client"); }
void accel_setup() {}
void accel_read() {
    // No accelerometer: honor manual rotation, default auto-rotation to zero.
    display_set_mirror_rotation(0);
}
extern "C" void dhcp_set_captiveportal_url() {}

#ifdef LINUX_STATIC_SERVICE
// The pypilot service exposes only the local pypilot and NMEA inputs.
// Satisfy the shared application hooks without the libcurl transport.
void linux_signalk_shutdown() {}
void signalk_poll() {}
void signalk_subscribe() {}
void signalk_send(std::string, float) {}
void signalk_send_instrument(int, float, OutputSource) {}
std::string signalk_output_status() { return "Disabled"; }
#endif
