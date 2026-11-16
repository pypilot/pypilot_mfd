/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#define RS422_SERIAL_TEST
#include "../main/rs422_serial.cpp"
#include <vector>

settings_t settings;
static unsigned power;
static bool fail_power;
static std::vector<std::pair<SerialNmeaPort, std::string>> received;
bool extio_set(uint8_t mask, bool on) {
    if(fail_power && on) return false;
    if(on) power |= mask; else power &= ~mask;
    return true;
}
bool extio_clr(uint8_t mask) { return extio_set(mask, false); }
bool serial_receive_nmea(const char *line, SerialNmeaPort port) {
    received.emplace_back(port, line); return true;
}

int main()
{
    const std::string line = "$GPXYZ,test*76";
    for(bool rgb : {false, true}) {
        hardware = hardware_defaults((rgb ? 8 : 2) * 1024 * 1024);
        ports[0].config = ports[1].config = ~0U;
        received.clear();
        settings.input_rs422_1 = settings.output_rs422_1 = true;
        settings.input_rs422_2 = settings.output_rs422_2 = false;
        rs422_serial_setup();
        assert(!mock_uart[1].installed && !mock_uart[2].installed && !power);
        assert(rs422_serial_status(0) == "not fitted on this board");
        settings.input_rs422_2 = settings.output_rs422_2 = true;
        settings.rs422_2_baud_rate = 38400;
        rs422_serial_poll();
        auto &u = mock_uart[2];
        assert(u.installed && u.tx == 17 && u.rx == 16 && u.baud == 38400);
        assert(power == (EXTIO_ENA_NMEA | (rgb ? EXTIO_ENA_NMEA2 : 0)));
        u.input = line.substr(0, 7); rs422_serial_poll(); assert(received.empty());
        u.input = line.substr(7) + "\r\n"; rs422_serial_poll();
        assert(received.size() == 1 && received[0].first == SerialNmeaPort::rs422_2 && received[0].second == line);
        assert(rs422_serial_write(1, line.c_str()) && u.output == line + "\r\n");
        u.space = 0; assert(!rs422_serial_write(1, line.c_str())); u.space = 2040;
        assert(!rs422_serial_write(0, line.c_str()));
        assert(!rs422_serial_write(1, "$GPXYZ,bad*00"));
        // Input fragments, pending TX, and RX bytes cannot cross a route change.
        u.input = line.substr(0, 7); rs422_serial_poll();
        int starts = u.starts;
        settings.output_rs422_2_sources = unsigned(OutputSource::usb);
        rs422_serial_poll(); assert(u.starts == starts + 1 && u.output.empty());
        u.input = line.substr(7) + "\n"; rs422_serial_poll(); assert(received.size() == 1);
        u.input = line + "\n"; u.events.push_back({UART_FIFO_OVF});
        rs422_serial_poll(); assert(received.size() == 1);
        settings.input_rs422_2 = false; rs422_serial_poll();
        u.input = line + "\n"; rs422_serial_poll(); assert(received.size() == 1);
        settings.input_rs422_2 = true; settings.rs422_2_baud_rate = 9600;
        rs422_serial_poll(); assert(u.baud == 9600 && received.size() == 1);
        settings.output_rs422_2 = false;
        assert(!rs422_serial_write(1, line.c_str()));
        settings.input_rs422_2 = false; rs422_serial_poll(); assert(!u.installed && !power);
        fail_power = true; settings.input_rs422_2 = true; rs422_serial_poll();
        assert(!u.installed && rs422_serial_status(1).find("power control fault") == 0);
        fail_power = false; settings.input_rs422_2 = false; rs422_serial_poll();
        mock_fail_install = true; settings.input_rs422_2 = true; rs422_serial_poll();
        assert(!u.installed && !power);
        mock_fail_install = false; settings.input_rs422_2 = false; rs422_serial_poll();
        settings.output_rs422_2_sources = 1;
    }
    // A future hardware override can populate UART1 independently of UART2.
    hardware.rs422[0] = {2, 15, EXTIO_ENA_NMEA1};
    ports[0].config = ~0U; rs422_serial_poll();
    assert(mock_uart[1].installed && mock_uart[1].tx == 2 && mock_uart[1].rx == 15);
    settings.input_rs422_1 = settings.output_rs422_1 = false; rs422_serial_poll();
    assert(!power);
    puts("PASS RS422: mono/RGB pin and power mapping, UART framing, bounded TX, reconfiguration, missing hardware and initialization faults");
}
