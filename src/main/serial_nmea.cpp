/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include "serial.h"
#include "usb_serial_protocol.h"
#include "settings.h"
#include "nmea.h"

bool serial_receive_nmea(const char *buf, SerialNmeaPort origin)
{
    bool enabled = origin == SerialNmeaPort::usb_host ? settings.input_usb_host :
                   origin == SerialNmeaPort::usb_device && settings.input_usb;
    if (!enabled || !usb_nmea_valid(buf)) return false;

    // Parsing may reject an unknown sentence type. Forward the original text
    // anyway; parsing must never turn a bridge into a sentence-type filter.
    nmea_parse_line(buf, USB_NMEA_DATA);
    std::string line(buf);
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
    line += "\r\n";
    if (settings.forward_nmea_serial_to_serial)
        serial_write_nmea(line.c_str(), origin);
    if (settings.forward_nmea_serial_to_wifi)
        nmea_write_wifi(line.c_str());
    return true;
}
