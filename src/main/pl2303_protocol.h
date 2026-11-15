/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#pragma once
#include "usb_serial_protocol.h"

// Protocol/initialization adapted from TinyUSB's MIT-licensed PL2303 support:
// https://github.com/hathach/tinyusb/blob/master/src/class/cdc/cdc_host.c
// https://github.com/hathach/tinyusb/blob/master/src/class/cdc/serial/pl2303.h
//
// Copyright (c) 2024 Heiko Kuester
// Copyright (c) 2019, 2024 Ha Thach (tinyusb.org)
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
// of the Software, and to permit persons to whom the Software is furnished to
// do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

enum class Pl2303Kind { legacy, hx, hxn, probe, unknown };

inline Pl2303Kind pl2303_kind(const UsbSerialDevice &d)
{
    if (d.device_class == 2 || d.ep0_size != 64) return Pl2303Kind::legacy;
    if (d.usb_version == 0x110 || d.usb_version == 0x101) return Pl2303Kind::hx;
    if (d.usb_version != 0x200) return Pl2303Kind::unknown;
    switch (d.revision) {
    case 0x300: case 0x500: return Pl2303Kind::probe; // TA/TB versus GT/GE.
    case 0x100: case 0x105: case 0x305: case 0x400: case 0x405:
    case 0x505: case 0x600: case 0x605: case 0x700: case 0x705:
        return Pl2303Kind::hxn;
    default: return Pl2303Kind::unknown;
    }
}

// Transfer returns zero on success, and accepts the USB setup fields plus data.
// Kept independent of IDF so variant selection/error paths can be tested on Linux.
// Standard rates <=230400 use ordinary little-endian CDC line coding on all
// these variants; arbitrary-rate divisor encodings are deliberately unsupported.
template<class Transfer>
int pl2303_initialize(const UsbSerialDevice &d, Transfer transfer)
{
    auto kind = pl2303_kind(d);
    if (kind == Pl2303Kind::unknown) return -1;
    uint8_t byte = 0;
    if (kind == Pl2303Kind::probe)
        kind = transfer(0xc0, 1, 0x8080, 0, 1, &byte) == 0 ? Pl2303Kind::hx : Pl2303Kind::hxn;

    if (kind == Pl2303Kind::hxn) {
        int err = transfer(0xc0, 0x81, 0x0a, 0, 1, &byte);
        if (err) return err;
        err = transfer(0x40, 0x80, 0x0a, (byte & ~0x1c) | 0x1c, 0, nullptr);
        if (err) return err; // Disable hardware/software flow control.
        return transfer(0x40, 0x80, 7, 3, 0, nullptr); // Reset both data pipes.
    }

    struct Command { bool read; uint16_t value, index; };
    const Command commands[] = {
        {true, 0x8484, 0}, {false, 0x0404, 0},
        {true, 0x8484, 0}, {true, 0x8383, 0}, {true, 0x8484, 0},
        {false, 0x0404, 1}, {true, 0x8484, 0}, {true, 0x8383, 0},
        {false, 0, 1}, {false, 1, 0},
        {false, 2, uint16_t(kind == Pl2303Kind::legacy ? 0x24 : 0x44)}
    };
    for (auto c : commands) {
        int err = transfer(c.read ? 0xc0 : 0x40, 1, c.value, c.index,
                           c.read ? 1 : 0, c.read ? &byte : nullptr);
        if (err) return err;
    }
    if (kind == Pl2303Kind::legacy) {
        int err = transfer(0x02, 1, 0, d.bulk_out, 0, nullptr); // CLEAR_FEATURE(HALT).
        if (err) return err;
        return transfer(0x02, 1, 0, d.bulk_in, 0, nullptr);
    }
    int err = transfer(0x40, 1, 8, 0, 0, nullptr);
    if (err) return err;
    return transfer(0x40, 1, 9, 0, 0, nullptr);
}
