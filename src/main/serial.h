/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#pragma once
#include <string>
#include "output_source.h"

enum class SerialNmeaPort { usb_device, usb_host, rs422_1, rs422_2 };

void serial_setup();
void serial_poll();
void serial_write_nmea(const char *buf, OutputSource origin = OutputSource::wireless);
// Platform transport only; forwarding policy is shared in serial_nmea.cpp.
bool serial_port_write(const char *buf, SerialNmeaPort destination);
// Accept a checksum-valid sentence, including types unknown to the MFD.
bool serial_receive_nmea(const char *buf, SerialNmeaPort origin);
bool serial_process_line(const std::string cmd);
