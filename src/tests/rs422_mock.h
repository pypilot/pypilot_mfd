/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#pragma once
#include <cassert>
#include <algorithm>
#include <deque>
#include <cstring>
#include <string>
using esp_err_t = int;
using uart_port_t = int;
constexpr int ESP_OK = 0, UART_DATA_8_BITS = 8, UART_PARITY_DISABLE = 0,
    UART_STOP_BITS_1 = 1, UART_HW_FLOWCTRL_DISABLE = 0, UART_SCLK_DEFAULT = 0,
    UART_PIN_NO_CHANGE = -1;
enum { UART_DATA, UART_FIFO_OVF, UART_BUFFER_FULL, UART_PARITY_ERR, UART_FRAME_ERR, UART_BREAK };
struct uart_event_t { int type; };
struct uart_config_t { int baud_rate, data_bits, parity, stop_bits, flow_ctrl, source_clk; };
using QueueHandle_t = std::deque<uart_event_t> *;
struct MockUart {
    bool installed = false;
    int tx = -1, rx = -1, baud = 0, starts = 0;
    size_t space = 2040;
    std::string input, output;
    std::deque<uart_event_t> events;
};
inline MockUart mock_uart[3];
inline bool mock_fail_install;
inline int uart_driver_install(int i, int rx, int tx, int events, QueueHandle_t *queue, int) {
    assert(i == 1 || i == 2); assert(rx == 2048 && tx == 2048 && events == 32);
    if(mock_fail_install) return 1;
    auto &u = mock_uart[i]; assert(!u.installed); u.installed = true; ++u.starts;
    *queue = &u.events; return ESP_OK;
}
inline int uart_driver_delete(int i) {
    auto &u = mock_uart[i]; assert(u.installed); u.installed = false;
    u.input.clear(); u.output.clear(); u.events.clear(); return ESP_OK;
}
inline int uart_param_config(int i, const uart_config_t *c) { mock_uart[i].baud = c->baud_rate; return ESP_OK; }
inline int uart_set_pin(int i, int tx, int rx, int, int) {
    mock_uart[i].tx = tx; mock_uart[i].rx = rx; return ESP_OK;
}
inline int uart_read_bytes(int i, void *buf, size_t len, int wait) {
    assert(wait == 0); auto &input = mock_uart[i].input;
    size_t n = std::min(len, input.size()); memcpy(buf, input.data(), n); input.erase(0, n); return n;
}
inline int uart_flush_input(int i) { mock_uart[i].input.clear(); return ESP_OK; }
inline int uart_get_tx_buffer_free_size(int i, size_t *space) { *space = mock_uart[i].space; return ESP_OK; }
inline int uart_write_bytes(int i, const void *data, size_t len) {
    auto &u = mock_uart[i]; assert(u.installed && u.space >= len);
    u.output.append(static_cast<const char *>(data), len); return len;
}
inline int xQueueReceive(QueueHandle_t q, uart_event_t *e, int wait) {
    assert(wait == 0); if(q->empty()) return 0; *e = q->front(); q->pop_front(); return 1;
}
inline void xQueueReset(QueueHandle_t q) { q->clear(); }
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGE(...) ((void)0)
