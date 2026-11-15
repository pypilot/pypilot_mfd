/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include "usb_serial_protocol.h"
#include <algorithm>

namespace {
constexpr unsigned rates[] = {115200, 4800, 9600, 38400, 57600, 19200, 230400};
int hex(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}
}
bool usb_serial_baud_valid(int baud)
{
    return baud == 0 || std::find(std::begin(rates), std::end(rates), unsigned(baud)) != std::end(rates);
}
bool usb_nmea_valid(std::string_view line)
{
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.remove_suffix(1);
    if (line.size() < 9 || line.size() >= usb_nmea_capacity ||
        (line[0] != '$' && line[0] != '!') || line[line.size()-3] != '*') return false;
    int hi = hex(line[line.size()-2]), lo = hex(line.back());
    if (hi < 0 || lo < 0) return false;
    uint8_t sum = 0;
    for (size_t i = 1; i < line.size()-3; ++i) {
        unsigned char c = line[i];
        if (c < 32 || c > 126 || c == '*' || c == '$' || c == '!') return false;
        sum ^= c;
    }
    return sum == (hi * 16 + lo);
}
UsbNmeaFramer::Result UsbNmeaFramer::feed(uint8_t c)
{
    if (c == '$' || c == '!') { length = 0; buffer[length++] = c; return incomplete; }
    if (!length) return incomplete; // Ignore boot logs, prompts and binary protocols.
    if (c == '\n' || c == '\r') {
        buffer[length] = 0;
        length = 0;
        return usb_nmea_valid(buffer) ? valid : rejected;
    }
    if (c < 32 || c > 126 || length == sizeof(buffer)-1) { reset(); return rejected; }
    buffer[length++] = c;
    return incomplete;
}
void UsbBaudDetector::start(unsigned configured, unsigned previous, uint64_t now)
{
    locked = configured != 0;
    rate = configured ? configured : (previous && usb_serial_baud_valid(previous) ? previous : rates[0]);
    candidate = 0;
    while (candidate < std::size(rates) && rates[candidate] != rate) ++candidate;
    if (candidate == std::size(rates)) candidate = 0;
    matches = 0;
    since = now;
}
bool UsbBaudDetector::observe(bool valid)
{
    if (locked) return false;
    if (!valid) matches = 0;
    else if (++matches >= 3) { locked = true; return true; }
    return false;
}
bool UsbBaudDetector::poll(uint64_t now)
{
    if (locked || now - since < 4000) return false;
    candidate = (candidate + 1) % std::size(rates);
    rate = rates[candidate];
    matches = 0;
    since = now;
    return true;
}
const char *usb_serial_driver_name(UsbSerialDriver driver)
{
    switch (driver) {
    case UsbSerialDriver::cdc: return "CDC-ACM";
    case UsbSerialDriver::ch34x: return "CH34x";
    case UsbSerialDriver::cp210x: return "CP210x";
    case UsbSerialDriver::ftdi: return "FTDI";
    case UsbSerialDriver::pl2303: return "PL2303";
    default: return "unsupported";
    }
}
bool usb_serial_identify(UsbSerialDevice &dev, const uint8_t *config, size_t length)
{
    UsbSerialDriver driver = UsbSerialDriver::none;
    if (dev.vid == 0x1a86 && (dev.pid == 0x7522 || dev.pid == 0x7523 || dev.pid == 0x5523))
        driver = UsbSerialDriver::ch34x;
    if (dev.vid == 0x10c4 && (dev.pid == 0xea60 || dev.pid == 0xea70 || dev.pid == 0xea71))
        driver = UsbSerialDriver::cp210x;
    if (dev.vid == 0x0403 && (dev.pid == 0x6001 || dev.pid == 0x6015))
        driver = UsbSerialDriver::ftdi;
    if (dev.vid == 0x067b && (dev.pid == 0x2303 || dev.pid == 0x23a3 ||
        dev.pid == 0x23b3 || dev.pid == 0x23c3 || dev.pid == 0x23d3 ||
        dev.pid == 0x23e3 || dev.pid == 0x23f3))
        driver = UsbSerialDriver::pl2303;
    // CH9102 uses CDC requests, not the CH340 vendor protocol.
    if (dev.vid == 0x1a86 && dev.pid == 0x55d4) driver = UsbSerialDriver::cdc;

    int intf = -1;
    uint8_t in = 0, out = 0;
    for (size_t offset = 0; offset + 2 <= length;) {
        const uint8_t *d = config + offset;
        if (d[0] < 2 || offset + d[0] > length) return false;
        if (d[1] == 4 && d[0] >= 9) { // Interface descriptor.
            intf = d[3] == 0 ? d[2] : -1; // Only alternate setting zero.
            in = out = 0;
            if (intf >= 0 && (driver == UsbSerialDriver::none || driver == UsbSerialDriver::cdc) &&
                d[5] == 2 && d[6] == 2) {
                dev.driver = UsbSerialDriver::cdc;
                dev.interface_number = intf;
                return true; // CDC driver resolves the associated data interface.
            }
        } else if (d[1] == 5 && d[0] >= 7 && intf >= 0 && (d[3] & 3) == 2) {
            if (d[2] & 0x80) in = d[2]; else out = d[2];
            if (in && out && driver != UsbSerialDriver::none) {
                dev.driver = driver;
                dev.interface_number = intf;
                dev.bulk_in = in; dev.bulk_out = out;
                return true;
            }
        }
        offset += d[0];
    }
    return false;
}
