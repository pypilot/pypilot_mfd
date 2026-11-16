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
    bool enabled = false;
    OutputSource source = OutputSource::none;
    data_source_e priority = USB_NMEA_DATA;
    switch(origin) {
    case SerialNmeaPort::usb_device: enabled = settings.input_usb; source = OutputSource::usb; break;
    case SerialNmeaPort::usb_host: enabled = settings.input_usb_host; source = OutputSource::usb_host; break;
    case SerialNmeaPort::rs422_1:
        enabled = settings.input_rs422_1 && settings.rs422_1_baud_rate;
        source = OutputSource::rs422_1; priority = RS422_NMEA_DATA; break;
    case SerialNmeaPort::rs422_2:
        enabled = settings.input_rs422_2 && settings.rs422_2_baud_rate;
        source = OutputSource::rs422_2; priority = RS422_NMEA_DATA; break;
    }
    if (!enabled || !usb_nmea_valid(buf)) return false;

    // Parsing may reject an unknown sentence type. Forward the original text
    // anyway; parsing must never turn a bridge into a sentence-type filter.
    nmea_parse_line(buf, priority, source);
    std::string line(buf);
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
    line += "\r\n";
    serial_write_nmea(line.c_str(), source);
    nmea_write_wifi(line.c_str(), source);
    return true;
}

void serial_write_nmea(const char *buf, OutputSource origin)
{
    const auto send = [&](SerialNmeaPort port, OutputSource self, bool enabled, OutputSources sources) {
        if(origin != self && output_source_enabled(enabled, sources, origin))
            serial_port_write(buf, port);
    };
    send(SerialNmeaPort::usb_device, OutputSource::usb, settings.output_usb, settings.output_usb_sources);
    send(SerialNmeaPort::usb_host, OutputSource::usb_host, settings.output_usb_host, settings.output_usb_host_sources);
    send(SerialNmeaPort::rs422_1, OutputSource::rs422_1,
         settings.output_rs422_1 && settings.rs422_1_baud_rate, settings.output_rs422_1_sources);
    send(SerialNmeaPort::rs422_2, OutputSource::rs422_2,
         settings.output_rs422_2 && settings.rs422_2_baud_rate, settings.output_rs422_2_sources);
}
