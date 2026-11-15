/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#pragma once
#include <string>

enum class SerialNmeaPort { local, usb_device, usb_host };

void serial_setup();
void serial_poll();
void serial_write_nmea(const char *buf, SerialNmeaPort origin = SerialNmeaPort::local);
// Accept a checksum-valid sentence, including types unknown to the MFD.
bool serial_receive_nmea(const char *buf, SerialNmeaPort origin);
bool serial_process_line(const std::string cmd);
