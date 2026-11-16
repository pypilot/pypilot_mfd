/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#pragma once

// Compact at runtime; settings and console commands use the names below.
// These network sources are raw NMEA, never native pypilot or Signal K data.
enum class OutputSource : unsigned {
    none = 0, wireless = 1, usb = 2, usb_host = 4, rs422_1 = 8, rs422_2 = 16,
    nmea_pypilot = 32, nmea_signalk = 64, nmea_tcp_client = 128, nmea_tcp_server = 256
};

constexpr unsigned local_output_sources = 31;
constexpr unsigned all_output_sources = 511;
struct OutputSources {
    unsigned mask;
    constexpr OutputSources(unsigned bits = 1) : mask(bits) {}
    constexpr operator unsigned() const { return mask; }
};

struct OutputSourceName { OutputSource source; const char *name; };
constexpr OutputSourceName output_source_names[] = {
    {OutputSource::wireless, "wireless"}, {OutputSource::usb, "usb_device"},
    {OutputSource::usb_host, "usb_host"}, {OutputSource::rs422_1, "rs422_1"},
    {OutputSource::rs422_2, "rs422_2"}, {OutputSource::nmea_pypilot, "nmea_pypilot"},
    {OutputSource::nmea_signalk, "nmea_signalk"},
    {OutputSource::nmea_tcp_client, "nmea_tcp_client"},
    {OutputSource::nmea_tcp_server, "nmea_tcp_server"}
};

inline bool output_source_enabled(bool enabled, unsigned sources, OutputSource origin)
{
    return enabled && (sources & static_cast<unsigned>(origin));
}
