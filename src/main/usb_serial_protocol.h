/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#pragma once
#include <cstddef>
#include <cstdint>
#include <string_view>

constexpr size_t usb_nmea_capacity = 256; // Includes the terminating NUL.
bool usb_nmea_valid(std::string_view line);
bool usb_serial_baud_valid(int baud); // Zero means receive-based detection.

// No allocation; each serial interface owns its own framing/detection state.
class UsbNmeaFramer {
public:
    enum Result { incomplete, valid, rejected };
    Result feed(uint8_t byte);
    void reset() { length = 0; }
    const char *line() const { return buffer; }
private:
    char buffer[usb_nmea_capacity]{};
    size_t length = 0;
};

class UsbBaudDetector {
public:
    void start(unsigned configured, unsigned previous, uint64_t now_ms);
    bool observe(bool valid_sentence);
    bool poll(uint64_t now_ms); // True when the UART needs a new rate.
    unsigned baud() const { return rate; }
    bool ready() const { return locked; }
private:
    unsigned rate = 115200, candidate = 0, matches = 0;
    bool locked = false;
    uint64_t since = 0;
};

enum class UsbSerialDriver { none, cdc, ch34x, cp210x, ftdi, pl2303 };
struct UsbSerialDevice {
    uint16_t vid = 0, pid = 0, usb_version = 0, revision = 0;
    uint8_t address = 0, device_class = 0, ep0_size = 0;
    uint8_t interface_number = 0, bulk_in = 0, bulk_out = 0;
    UsbSerialDriver driver = UsbSerialDriver::none;
};
bool usb_serial_identify(UsbSerialDevice &device, const uint8_t *configuration, size_t length);
const char *usb_serial_driver_name(UsbSerialDriver driver);
