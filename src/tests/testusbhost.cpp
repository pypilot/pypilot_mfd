/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#define USB_HOST_SERIAL_TEST
#include "../main/usb_host_serial.cpp"

settings_t settings;
static bool powered;
static std::vector<std::string> delivered;
bool extio_set(uint8_t mask, bool value) { assert(mask == EXTIO_ENA_USB); powered = value; return true; }
bool serial_receive_nmea(const char *s, SerialNmeaPort origin)
{ assert(origin == SerialNmeaPort::usb_host); delivered.emplace_back(s); return true; }
static void plug()
{ mock_present = true; mock_driver.new_dev_cb(&mock_device); }
static void unplug()
{
    mock_present = false;
    if (mock_open) {
        cdc_acm_host_dev_event_data_t event{CDC_ACM_HOST_DEVICE_DISCONNECTED};
        mock_callbacks.event_cb(&event, nullptr);
    }
}
static void input(const std::string &s)
{ mock_callbacks.data_cb(reinterpret_cast<const uint8_t *>(s.data()), s.size(), nullptr); }

int main()
{
    const std::string line = "$GPXYZ,test*76";
    assert(usb_nmea_valid(line));
    settings.input_usb_host = settings.output_usb_host = false;
    settings.usb_host_baud_rate = 4800;
    usb_host_serial_setup();
    assert(powered && mock_worker);
    plug();
    mock_steps = {
        [&] { // Power-only enumeration never claims the interface.
            assert(port.state == power_only && !mock_open);
            settings.input_usb_host = settings.output_usb_host = true;
            usb_host_serial_poll();
        },
        [&] {
            assert(port.state == ready && mock_open && mock_rate == 4800);
            assert(mock_dtr && mock_rts); // Native CDC.
            input(line.substr(0, 8));
        },
        [&] { usb_host_serial_poll(); assert(delivered.empty()); input(line.substr(8) + "\r\n"); },
        [&] {
            usb_host_serial_poll(); assert(delivered == std::vector<std::string>{line});
            assert(usb_host_serial_write(line.c_str()));
        },
        [&] {
            assert(mock_sent == std::vector<std::string>{line + "\r\n"});
            input(line + "\n");
            assert(usb_host_serial_write(line.c_str()));
            unplug(); plug(); // Queued RX/TX must not cross this reconnect.
        },
        [&] {
            usb_host_serial_poll();
            assert(mock_open && mock_opens == 2 && mock_closes == 1);
            assert(delivered.size() == 1 && mock_sent.size() == 1);
            input(line.substr(0, 7));
        },
        [&] { // Drop a callback to simulate a queue overflow in a split sentence.
            ++port.sequence;
            input(line.substr(7) + "\n");
        },
        [&] {
            usb_host_serial_poll(); assert(delivered.size() == 1);
            for (int i = 0; i < 40; ++i) input(line + "\n");
        },
        [&] { // Both queues are bounded, and overflow is counted.
            assert(port.dropped > 0 && port.lines->data.size() == 16);
            settings.input_usb_host = settings.output_usb_host = false;
            usb_host_serial_poll(); assert(delivered.size() == 1);
        },
        [&] {
            assert(port.state == power_only && !mock_open && powered);
            unplug(); mock_time_us += 600000;
        },
        [&] {
            assert(port.identity == 0);
            settings.input_usb_host = settings.output_usb_host = true;
            settings.usb_host_baud_rate = 0; usb_host_serial_poll();
        },
        [&] { assert(port.state == waiting); plug(); },
        [&] {
            assert(port.state == detecting && mock_rate == 115200);
            assert(!usb_host_serial_write(line.c_str()));
            mock_time_us += 4000000;
        },
        [&] { assert(mock_rate == 4800); input(line + "\n" + line + "\n" + line + "\n"); },
        [&] {
            assert(port.state == ready);
            usb_host_serial_poll(); assert(delivered.size() == 2);
            assert(usb_host_serial_write(line.c_str()));
            settings.usb_host_baud_rate = 9600; usb_host_serial_poll();
            mock_fail_baud = true;
        },
        [&] {
            assert(port.state == fault && !mock_open && !port.accepting);
            assert(mock_sent.size() == 1); // Discard TX from the old configuration.
            mock_fail_baud = false; mock_time_us += 5000000;
        },
        [&] {
            assert(port.state == ready && mock_rate == 9600);
            assert(usb_host_serial_write(line.c_str()));
            settings.output_usb_host_sources = unsigned(OutputSource::rs422_2);
            usb_host_serial_poll();
        },
        [&] {
            assert(port.state == ready && mock_rate == 9600);
            assert(mock_sent.size() == 1); // Old-route TX cannot cross a source-list edit.
            unplug();
        },
        [&] { assert(port.state == waiting && !mock_open && !port.accepting); }
    };
    try { mock_worker(nullptr); } catch (MockDone &) {}
    assert(mock_steps.empty() && mock_opens == mock_closes);
    vQueueDelete(port.devices); vQueueDelete(port.rx); vQueueDelete(port.lines); vQueueDelete(port.tx);
    puts("PASS USB worker: power-only, RX/TX, reconnects, queue overflow, baud scan, configuration failure/retry");
}
