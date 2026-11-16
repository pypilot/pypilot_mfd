/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include "rs422_serial.h"

#if !defined(__linux__) || defined(RS422_SERIAL_TEST)
#include <cstring>
#ifdef RS422_SERIAL_TEST
#include "rs422_mock.h"
#else
#include <driver/uart.h>
#include <esp_log.h>
#include <freertos/queue.h>
#endif
#include "hardware.h"
#include "extio.h"
#include "serial.h"
#include "settings.h"
#include "usb_serial_protocol.h"

namespace {
constexpr const char *TAG = "rs422";
struct Port {
    uint32_t config = ~0U;
    bool installed = false;
    QueueHandle_t events = nullptr;
    UsbNmeaFramer framer;
    const char *status = "disabled";
    unsigned dropped = 0;
} ports[2];

uint32_t configuration(unsigned i)
{
    int baud = i ? settings.rs422_2_baud_rate : settings.rs422_1_baud_rate;
    bool input = i ? settings.input_rs422_2 : settings.input_rs422_1;
    bool output = i ? settings.output_rs422_2 : settings.output_rs422_1;
    unsigned sources = i ? settings.output_rs422_2_sources.mask : settings.output_rs422_1_sources.mask;
    if(!baud || !usb_serial_baud_valid(baud) || (!input && !output)) return 0;
    return (uint32_t(baud) << 11) | (sources << 2) | (input ? 1 : 0) | (output ? 2 : 0);
}

void stop(unsigned i)
{
    auto &port = ports[i];
    const auto &pins = hardware.rs422[i];
    if(pins.enable) extio_clr(pins.enable);
    if(port.installed) uart_driver_delete(static_cast<uart_port_t>(i + 1));
    port.installed = false;
    port.events = nullptr;
    port.framer.reset();
}

void configure()
{
    uint32_t wanted[2] = {configuration(0), configuration(1)};
    bool changed = false, any = false;
    for(unsigned i = 0; i < 2; ++i) {
        const auto &pins = hardware.rs422[i];
        if(wanted[i] && pins.tx >= 0 && pins.rx >= 0) any = true;
        if(ports[i].config != wanted[i]) { stop(i); changed = true; }
    }
    if(!changed) return;
    // The mono board uses GPIO14; RGB uses the shared regulator plus each
    // port's load switch. DE and /RE are hardwired for full-duplex operation.
    bool powered = extio_set(EXTIO_ENA_NMEA, any);
    for(unsigned i = 0; i < 2; ++i) {
        auto &port = ports[i];
        if(port.config == wanted[i]) continue;
        port.config = wanted[i];
        const auto &pins = hardware.rs422[i];
        if(pins.tx < 0 || pins.rx < 0) { port.status = "not fitted on this board"; continue; }
        if(!wanted[i]) { port.status = "disabled"; continue; }
        if(!powered) { port.status = "power control fault"; continue; }
        const auto uart = static_cast<uart_port_t>(i + 1);
        uart_config_t config{};
        config.baud_rate = wanted[i] >> 11;
        config.data_bits = UART_DATA_8_BITS;
        config.parity = UART_PARITY_DISABLE;
        config.stop_bits = UART_STOP_BITS_1;
        config.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
        config.source_clk = UART_SCLK_DEFAULT;
        esp_err_t err = uart_driver_install(uart, 2048, 2048, 32, &port.events, 0);
        port.installed = err == ESP_OK;
        if(!err) err = uart_param_config(uart, &config);
        if(!err) err = uart_set_pin(uart, pins.tx, pins.rx, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
        if(err || (pins.enable && !extio_set(pins.enable))) {
            ESP_LOGE(TAG, "RS422 %u initialization failed (%d)", i + 1, int(err));
            stop(i); port.status = "UART or power control fault";
            continue;
        }
        port.status = "ready";
        ESP_LOGI(TAG, "RS422 %u: TX GPIO%d RX GPIO%d, %d baud", i + 1, pins.tx, pins.rx, config.baud_rate);
    }
    if(!ports[0].installed && !ports[1].installed) extio_clr(EXTIO_ENA_NMEA);
}
} // namespace

void rs422_serial_setup() { configure(); }
void rs422_serial_poll()
{
    configure();
    for(unsigned i = 0; i < 2; ++i) {
        auto &port = ports[i];
        if(!port.installed) continue;
        const auto uart = static_cast<uart_port_t>(i + 1);
        uart_event_t event;
        bool damaged = false;
        for(int n = 0; n < 32 && xQueueReceive(port.events, &event, 0); ++n)
            if(event.type == UART_FIFO_OVF || event.type == UART_BUFFER_FULL ||
               event.type == UART_PARITY_ERR || event.type == UART_FRAME_ERR || event.type == UART_BREAK)
                damaged = true;
        if(damaged) {
            uart_flush_input(uart); port.framer.reset(); ++port.dropped;
            xQueueReset(port.events);
        }
        // Drain disabled input too. Never feed a stale sentence after enabling it.
        for(unsigned n = 0; n < 8; ++n) {
            uint8_t buffer[256];
            int count = uart_read_bytes(uart, buffer, sizeof buffer, 0);
            if(count <= 0) break;
            if(!(port.config & 1)) continue;
            for(int k = 0; k < count; ++k)
                if(port.framer.feed(buffer[k]) == UsbNmeaFramer::valid)
                    serial_receive_nmea(port.framer.line(), i ? SerialNmeaPort::rs422_2 : SerialNmeaPort::rs422_1);
        }
    }
}

bool rs422_serial_write(unsigned i, const char *line)
{
    if(i >= 2 || !usb_nmea_valid(line)) return false;
    configure(); // Settings may have changed since the last serial_poll.
    auto &port = ports[i];
    if(!port.installed || !(port.config & 2)) return false;
    const auto uart = static_cast<uart_port_t>(i + 1);
    size_t length = strlen(line);
    while(length && (line[length - 1] == '\r' || line[length - 1] == '\n')) --length;
    char buffer[usb_nmea_capacity + 2];
    memcpy(buffer, line, length);
    buffer[length++] = '\r'; buffer[length++] = '\n';
    size_t space = 0;
    // Sole writer, app_main: the ISR can only free space. Reserve room for
    // IDF's TX event/header and wrapping NOSPLIT chunks before enqueueing.
    // Drop a whole sentence on congestion instead of stalling graphics on TX.
    if(uart_get_tx_buffer_free_size(uart, &space) != ESP_OK || space < 2 * (length + 64)) {
        ++port.dropped; return false;
    }
    return uart_write_bytes(uart, buffer, length) == int(length);
}

std::string rs422_serial_status(unsigned i)
{
    if(i >= 2) return "invalid port";
    return std::string(ports[i].status) + (ports[i].dropped ? "; dropped " + std::to_string(ports[i].dropped) : "");
}
#else
void rs422_serial_setup() {}
void rs422_serial_poll() {}
bool rs422_serial_write(unsigned, const char *) { return false; }
std::string rs422_serial_status(unsigned) { return "physical UART not emulated on Linux"; }
#endif
