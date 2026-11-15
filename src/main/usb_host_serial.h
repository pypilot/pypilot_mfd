/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#pragma once
#include <string>

void usb_host_serial_setup();
void usb_host_serial_poll();
// Nonblocking enqueue. Returns false when disconnected, detecting baud,
// disabled, or full. Never retains data across a reconnect/configuration change.
bool usb_host_serial_write(const char *sentence);
std::string usb_host_serial_status();
