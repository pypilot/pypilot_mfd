/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#pragma once
// Deterministic, single-threaded USB/FreeRTOS substitute. Runs the production
// worker and callbacks, without claiming to emulate electrical timing or IDF.
#include <cassert>
#include <deque>
#include <functional>
#include <string>
#include <vector>
#include <cstring>

using esp_err_t = int;
constexpr int ESP_OK = 0, ESP_FAIL = 1, ESP_ERR_NOT_SUPPORTED = 2, ESP_ERR_NOT_FOUND = 3;
constexpr int ESP_INTR_FLAG_LEVEL1 = 1, tskNO_AFFINITY = -1, pdPASS = 1, pdTRUE = 1;
constexpr uint32_t portMAX_DELAY = UINT32_MAX, USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS = 1;
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGE(...) ((void)0)
#define pdMS_TO_TICKS(x) (x)
inline const char *esp_err_to_name(int) { return "mock failure"; }
inline int64_t mock_time_us;
inline int64_t esp_timer_get_time() { return mock_time_us; }
struct MockQueue { size_t capacity, size; std::deque<std::vector<uint8_t>> data; };
using QueueHandle_t = MockQueue *;
inline QueueHandle_t xQueueCreate(size_t n, size_t size) { return new MockQueue{n, size, {}}; }
inline void vQueueDelete(QueueHandle_t q) { delete q; }
inline int xQueueSend(QueueHandle_t q, const void *data, int)
{
    if (q->data.size() == q->capacity) return 0;
    auto p = static_cast<const uint8_t *>(data);
    q->data.emplace_back(p, p + q->size); return pdTRUE;
}
inline int xQueueReceive(QueueHandle_t q, void *data, int)
{
    if (q->data.empty()) return 0;
    memcpy(data, q->data.front().data(), q->size); q->data.pop_front(); return pdTRUE;
}
inline int xQueueOverwrite(QueueHandle_t q, const void *data)
{
    q->data.clear(); return xQueueSend(q, data, 0);
}
inline void (*mock_worker)(void *);
inline int xTaskCreate(void (*fn)(void *), const char *name, int, void *, int, void *)
{
    if (std::string(name) == "usb_serial") mock_worker = fn;
    return pdPASS;
}
struct MockDone {};
inline std::deque<std::function<void()>> mock_steps;
inline void vTaskDelay(unsigned ms)
{
    mock_time_us += ms * 1000;
    if (mock_steps.empty()) throw MockDone{};
    auto fn = mock_steps.front(); mock_steps.pop_front(); fn();
}
struct usb_device_desc_t {
    uint16_t idVendor = 0x1546, idProduct = 0x01a7, bcdUSB = 0x200, bcdDevice = 0x100;
    uint8_t bDeviceClass = 2, bMaxPacketSize0 = 64;
};
struct __attribute__((packed)) usb_config_desc_t { uint8_t length, type; uint16_t wTotalLength; };
inline uint8_t mock_descriptor[] = {9,2,18,0,1,1,0,0x80,50, 9,4,0,0,1,2,2,1,0};
struct usb_device_info_t { uint8_t dev_addr; };
using usb_device_handle_t = void *;
inline usb_device_desc_t mock_device;
inline bool mock_present = false;
inline int usb_host_get_device_descriptor(void *, const usb_device_desc_t **d) { *d = &mock_device; return 0; }
inline int usb_host_get_active_config_descriptor(void *, const usb_config_desc_t **d)
{ *d = reinterpret_cast<const usb_config_desc_t *>(mock_descriptor); return 0; }
inline int usb_host_device_info(void *, usb_device_info_t *info) { info->dev_addr = 1; return 0; }
inline int usb_host_device_addr_list_fill(int, uint8_t *addresses, int *count)
{ *count = mock_present ? 1 : 0; if (mock_present) addresses[0] = 1; return 0; }
struct usb_host_config_t { int intr_flags; };
inline int usb_host_install(const usb_host_config_t *) { return 0; }
inline int usb_host_lib_handle_events(uint32_t, uint32_t *events) { *events = 0; return 0; }
inline int usb_host_device_free_all() { return 0; }

enum { CDC_ACM_HOST_DEVICE_DISCONNECTED, CDC_ACM_HOST_ERROR };
struct cdc_acm_host_dev_event_data_t { int type; };
struct cdc_acm_host_device_config_t {
    uint32_t connection_timeout_ms;
    size_t in_buffer_size, out_buffer_size;
    void (*event_cb)(const cdc_acm_host_dev_event_data_t *, void *);
    bool (*data_cb)(const uint8_t *, size_t, void *);
    void *user_arg;
};
struct cdc_acm_host_driver_config_t {
    size_t driver_task_stack_size;
    unsigned driver_task_priority;
    int xCoreID;
    void (*new_dev_cb)(usb_device_handle_t);
};
using cdc_acm_dev_hdl_t = void *;
struct cdc_acm_line_coding_t { uint32_t dwDTERate; uint8_t bCharFormat, bParityType, bDataBits; };
inline cdc_acm_host_driver_config_t mock_driver;
inline cdc_acm_host_device_config_t mock_callbacks;
inline unsigned mock_opens, mock_closes, mock_rate;
inline bool mock_open, mock_dtr, mock_rts, mock_fail_baud;
inline std::vector<std::string> mock_sent;
inline int cdc_acm_host_install(const cdc_acm_host_driver_config_t *c) { mock_driver = *c; return 0; }
inline int cdc_acm_host_open(uint16_t vid, uint16_t pid, uint8_t,
                            const cdc_acm_host_device_config_t *c, cdc_acm_dev_hdl_t *handle)
{
    assert(!mock_open);
    if (!mock_present || vid != mock_device.idVendor || pid != mock_device.idProduct) return ESP_ERR_NOT_FOUND;
    ++mock_opens; mock_open = true; mock_callbacks = *c; *handle = &mock_device; return 0;
}
inline int cdc_acm_host_close(cdc_acm_dev_hdl_t) { assert(mock_open); mock_open = false; ++mock_closes; return 0; }
inline int cdc_acm_host_line_coding_set(cdc_acm_dev_hdl_t, const cdc_acm_line_coding_t *c)
{ assert(c->bDataBits == 8 && !c->bCharFormat && !c->bParityType); mock_rate = c->dwDTERate; return mock_fail_baud ? ESP_FAIL : ESP_OK; }
inline int cdc_acm_host_set_control_line_state(cdc_acm_dev_hdl_t, bool dtr, bool rts)
{ mock_dtr = dtr; mock_rts = rts; return 0; }
inline int cdc_acm_host_send_custom_request(cdc_acm_dev_hdl_t, uint8_t, uint8_t, uint16_t, uint16_t, uint16_t, uint8_t *) { return 0; }
inline int cdc_acm_host_data_tx_blocking(cdc_acm_dev_hdl_t, const uint8_t *bytes, size_t len, uint32_t)
{ assert(mock_open && mock_present); mock_sent.emplace_back(reinterpret_cast<const char *>(bytes), len); return 0; }
inline int ch34x_vcp_open(uint16_t p, uint8_t i, const cdc_acm_host_device_config_t *c, cdc_acm_dev_hdl_t *h)
{ return cdc_acm_host_open(0x1a86, p, i, c, h); }
inline int cp210x_vcp_open(uint16_t p, uint8_t i, const cdc_acm_host_device_config_t *c, cdc_acm_dev_hdl_t *h)
{ return cdc_acm_host_open(0x10c4, p, i, c, h); }
inline int ftdi_vcp_open(uint16_t p, uint8_t i, const cdc_acm_host_device_config_t *c, cdc_acm_dev_hdl_t *h)
{ return cdc_acm_host_open(0x0403, p, i, c, h); }
