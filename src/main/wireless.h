/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

void wireless_scan();
void wireless_program_channel();
bool wireless_unlock_channel(const std::string &mac);

void wireless_toggle_mode();
void wireless_setup();
void wireless_poll();
bool wireless_network_available();

extern bool wifi_connected;
extern uint64_t espnow_message_count, espnow_message_bytes;
extern uint64_t wireless_rx_bytes, wireless_tx_bytes;
