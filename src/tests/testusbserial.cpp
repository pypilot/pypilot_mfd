/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include <cassert>
#include <cstdio>
#include <string>
#include <vector>
#include "usb_serial_protocol.h"
#include "pl2303_protocol.h"
#include "settings.h"
#include "serial.h"
#include "nmea.h"

settings_t settings;
static std::string parsed, forwarded, wireless;
static SerialNmeaPort forwarded_origin;
static OutputSource parsed_origin, network_origin;
bool nmea_parse_line(const char *s, data_source_e source, OutputSource origin)
{
    assert(source == USB_NMEA_DATA);
    parsed_origin = origin;
    parsed = s;
    return false; // Deliberately unknown to the application parser.
}
bool serial_port_write(const char *s, SerialNmeaPort destination) { forwarded = s; forwarded_origin = destination; return true; }
void nmea_write_wifi(const char *s, OutputSource origin) { wireless = s; network_origin = origin; }

static std::string sentence(std::string body, char start = '$')
{
    unsigned sum = 0;
    for (unsigned char c : body) sum ^= c;
    char tail[4];
    snprintf(tail, sizeof tail, "*%02X", sum);
    return start + body + tail;
}

static void framing()
{
    auto gps = sentence("GPRMC,120000,A,3748.000,N,12224.000,W,5.5,125.0,141126,,,A");
    auto ais = sentence("AIVDM,1,1,,A,13aG?P0000,0", '!');
    auto unknown = sentence("GPXYZ,unrecognized,type");
    assert(usb_nmea_valid(gps) && usb_nmea_valid(ais));
    assert(usb_nmea_valid(unknown + "\r\n"));
    assert(!usb_nmea_valid(gps + "x"));
    assert(!usb_nmea_valid("$GPRMC*ZZ"));
    std::string bad = gps; bad[8] ^= 1;
    assert(!usb_nmea_valid(bad));
    assert(!usb_nmea_valid(sentence("GPXYZ,\t")));

    UsbNmeaFramer framer;
    std::vector<std::string> lines;
    unsigned rejected = 0;
    auto feed = [&](const std::string &bytes) {
        for (unsigned char c : bytes) {
            auto result = framer.feed(c);
            if (result == UsbNmeaFramer::valid) lines.emplace_back(framer.line());
            if (result == UsbNmeaFramer::rejected) ++rejected;
        }
    };
    feed("Boot log\r\n> " + gps.substr(0, 17));
    assert(lines.empty());
    feed(gps.substr(17) + "\r");
    feed("\n" + ais + "\n" + unknown + "\r\n");
    assert((lines == std::vector<std::string>{gps, ais, unknown}));
    feed(bad + "\n");
    feed("$" + std::string(300, 'x') + "\n");
    feed(std::string("$GP") + char(0) + "XYZ,garbage\n");
    assert(rejected == 3 && lines.size() == 3);
    feed("$partial"); framer.reset(); feed("tail*00\n");
    assert(lines.size() == 3); // A disconnect/queue gap cannot splice a sentence.
    feed("$broken" + gps + "\n");
    assert(lines.size() == 4 && lines.back() == gps);
    auto longest = sentence(std::string(251, 'X'));
    assert(longest.size() == 255 && usb_nmea_valid(longest));
    feed(longest + "\n");
    assert(lines.back() == longest);
    assert(!usb_nmea_valid(sentence(std::string(252, 'X'))));
}

static void baud_detection()
{
    assert(usb_serial_baud_valid(0) && usb_serial_baud_valid(4800));
    assert(!usb_serial_baud_valid(-1) && !usb_serial_baud_valid(12345));
    UsbBaudDetector detector;
    detector.start(9600, 0, 0);
    assert(detector.ready() && detector.baud() == 9600 && !detector.poll(999999));
    detector.start(0, 0, 100);
    assert(!detector.ready() && detector.baud() == 115200);
    assert(!detector.poll(4099) && detector.poll(4100) && detector.baud() == 4800);
    assert(!detector.observe(true) && !detector.observe(true));
    assert(!detector.observe(false));
    assert(!detector.observe(true) && !detector.observe(true) && detector.observe(true));
    assert(detector.ready() && !detector.poll(1000000)); // No unlock on an idle GPS.
    detector.start(0, 38400, 0);
    assert(detector.baud() == 38400 && !detector.ready());
    std::vector<unsigned> rates;
    for (unsigned t = 4000; t <= 28000; t += 4000) {
        assert(detector.poll(t)); rates.push_back(detector.baud());
    }
    assert((rates == std::vector<unsigned>{57600, 19200, 230400, 115200, 4800, 9600, 38400}));
}

static void identification()
{
    // A vendor interface with bulk endpoints in nonstandard descriptor order.
    const uint8_t vendor[] = {9,2,32,0,1,1,0,0x80,50,
        9,4,3,0,2,0xff,0,0,0, 7,5,0x83,2,64,0,0, 7,5,4,2,64,0,0};
    const uint8_t cdc[] = {9,2,18,0,1,1,0,0x80,50, 9,4,0,0,1,2,2,1,0};
    const struct {uint16_t vid, pid; UsbSerialDriver driver;} cases[] = {
        {0x1a86,0x7523,UsbSerialDriver::ch34x}, {0x1a86,0x5523,UsbSerialDriver::ch34x},
        {0x10c4,0xea60,UsbSerialDriver::cp210x}, {0x0403,0x6001,UsbSerialDriver::ftdi},
        {0x0403,0x6015,UsbSerialDriver::ftdi}, {0x067b,0x2303,UsbSerialDriver::pl2303},
        {0x067b,0x23f3,UsbSerialDriver::pl2303}, {0x1a86,0x55d4,UsbSerialDriver::cdc}
    };
    for (auto c : cases) {
        UsbSerialDevice d; d.vid = c.vid; d.pid = c.pid;
        assert(usb_serial_identify(d, vendor, sizeof vendor));
        assert(d.driver == c.driver && d.interface_number == 3 && d.bulk_in == 0x83 && d.bulk_out == 4);
    }
    UsbSerialDevice d; d.vid = 0x1546; d.pid = 0x01a7; // Native u-blox.
    assert(usb_serial_identify(d, cdc, sizeof cdc) && d.driver == UsbSerialDriver::cdc);
    d.vid = 0x1a86; d.pid = 0x55d4;
    assert(usb_serial_identify(d, cdc, sizeof cdc) && d.interface_number == 0);
    d.vid = 0x9999; d.pid = 1;
    assert(!usb_serial_identify(d, vendor, sizeof vendor));
    uint8_t corrupt[] = {0,4};
    assert(!usb_serial_identify(d, corrupt, sizeof corrupt));
    assert(!usb_serial_identify(d, vendor, 13));
    uint8_t hid[] = {9,4,0,0,1,3,0,0,0};
    assert(!usb_serial_identify(d, hid, sizeof hid));
}

static void prolific()
{
    struct Request {uint8_t type, request; uint16_t value, index, length;};
    std::vector<Request> requests;
    int fail_at = -1;
    auto transfer = [&](uint8_t type, uint8_t request, uint16_t value, uint16_t index,
                        uint16_t length, uint8_t *data) {
        requests.push_back({type, request, value, index, length});
        if (int(requests.size()) == fail_at) return 123;
        if (data && length) *data = 0x80;
        return 0;
    };
    UsbSerialDevice d; d.ep0_size = 8; d.bulk_in = 0x83; d.bulk_out = 4;
    assert(pl2303_kind(d) == Pl2303Kind::legacy);
    assert(pl2303_initialize(d, transfer) == 0 && requests.size() == 13);
    assert(requests[11].type == 2 && requests[11].index == 4);
    assert(requests[12].type == 2 && requests[12].index == 0x83);
    d.ep0_size = 64; d.usb_version = 0x110;
    requests.clear();
    assert(pl2303_kind(d) == Pl2303Kind::hx && pl2303_initialize(d, transfer) == 0);
    assert(requests[10].index == 0x44 && requests[11].value == 8 && requests[12].value == 9);
    requests.clear(); fail_at = 4;
    assert(pl2303_initialize(d, transfer) == 123 && requests.size() == 4);
    requests.clear(); fail_at = -1;
    d.usb_version = 0x200; d.revision = 0x105;
    assert(pl2303_kind(d) == Pl2303Kind::hxn && pl2303_initialize(d, transfer) == 0);
    assert(requests.size() == 3 && requests[0].request == 0x81);
    assert(requests[1].index == 0x9c && requests[2].value == 7 && requests[2].index == 3);
    d.revision = 0x300; requests.clear(); fail_at = 1;
    assert(pl2303_initialize(d, transfer) == 0 && requests.size() == 4);
    assert(requests[0].value == 0x8080 && requests[1].request == 0x81); // HXN probe.
    requests.clear(); fail_at = -1;
    assert(pl2303_initialize(d, transfer) == 0 && requests.size() == 14); // TA probe.
    d.usb_version = 0x300; requests.clear();
    assert(pl2303_initialize(d, transfer) == -1 && requests.empty());
}

static void routing()
{
    auto unknown = sentence("GPXYZ,unrecognized,type");
    settings.input_usb_host = settings.input_usb = true;
    settings.output_usb = settings.output_usb_host = true;
    settings.output_usb_sources = unsigned(OutputSource::usb_host);
    settings.output_usb_host_sources = unsigned(OutputSource::usb);
    assert(serial_receive_nmea(unknown.c_str(), SerialNmeaPort::usb_host));
    assert(parsed == unknown && forwarded == unknown + "\r\n" && wireless == forwarded);
    assert(forwarded_origin == SerialNmeaPort::usb_device);
    assert(parsed_origin == OutputSource::usb_host && network_origin == parsed_origin);
    assert(serial_receive_nmea((unknown + "\r\n").c_str(), SerialNmeaPort::usb_device));
    assert(forwarded_origin == SerialNmeaPort::usb_host && forwarded == unknown + "\r\n");
    assert(parsed_origin == OutputSource::usb && network_origin == parsed_origin);
    parsed.clear(); forwarded.clear(); wireless.clear();
    assert(!serial_receive_nmea("$GPXYZ,corrupt*FF", SerialNmeaPort::usb_host));
    settings.input_usb_host = false;
    assert(!serial_receive_nmea(unknown.c_str(), SerialNmeaPort::usb_host));
    settings.input_usb = false;
    assert(!serial_receive_nmea(unknown.c_str(), SerialNmeaPort::usb_device));
    assert(parsed.empty() && forwarded.empty() && wireless.empty());
    settings.input_usb_host = true;
    settings.output_usb_sources = settings.output_usb_host_sources = 1;
    assert(serial_receive_nmea(unknown.c_str(), SerialNmeaPort::usb_host));
    assert(parsed == unknown && forwarded.empty() && wireless == unknown + "\r\n");
    assert(network_origin == OutputSource::usb_host);
}

int main()
{
    framing(); baud_detection(); identification(); prolific(); routing();
    puts("PASS USB serial: framing, checksums, baud detection, descriptors, PL2303 protocol, routing");
}
