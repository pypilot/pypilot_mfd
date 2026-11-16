/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include "usb_host_serial.h"
#ifndef __linux__
#include "sdkconfig.h"
#endif

#if defined(CONFIG_IDF_TARGET_ESP32S3) && (!defined(__linux__) || defined(USB_HOST_SERIAL_TEST))
#if defined(CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG) || defined(CONFIG_ESP_CONSOLE_SECONDARY_USB_SERIAL_JTAG)
#error "USB host needs the native USB PHY. Use the UART console and secondary console None."
#endif
#ifdef CONFIG_USB_HOST_HUBS_SUPPORTED
#error "This USB serial port currently supports one directly connected device; disable USB host hubs."
#endif
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#ifdef USB_HOST_SERIAL_TEST
#include "usb_host_mock.h"
#else
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "usb/usb_host.h"
#include "usb/cdc_acm_host.h"
#include "usb/vcp_ch34x.h"
#include "usb/vcp_cp210x.h"
#include "usb/vcp_ftdi.h"
#endif
#include "usb_serial_protocol.h"
#include "pl2303_protocol.h"
#include "settings.h"
#include "serial.h"
#include "extio.h"

namespace {
constexpr const char *TAG = "usb_host";
enum State { starting, power_only, waiting, opening, detecting, ready, fault };
constexpr const char *state_names[] = {"starting", "power only", "waiting for device",
                                      "opening", "detecting baud", "ready", "fault"};
// Only the worker touches device handles and performs blocking USB calls.
// The CDC callback copies bytes into a bounded queue; app_main handles NMEA.
struct RxPacket {
    uint32_t epoch, sequence;
    uint16_t size;
    uint8_t data[128];
};
struct Sentence {
    uint32_t epoch, config;
    char data[usb_nmea_capacity + 2]; // Room to append CRLF.
};
struct HostPort {
    QueueHandle_t devices = nullptr, rx = nullptr, lines = nullptr, tx = nullptr;
    std::atomic<uint32_t> config{0}, epoch{1}, sequence{0}, baud{0}, identity{0};
    std::atomic<uint32_t> received{0}, transmitted{0}, dropped{0}, errors{0};
    std::atomic<bool> accepting{false}, disconnected{false};
    std::atomic<State> state{starting};
} port;

uint32_t config_snapshot()
{
    int rate = settings.usb_host_baud_rate;
    if (!usb_serial_baud_valid(rate)) rate = 38400;
    return (uint32_t(rate) << 11) | (settings.output_usb_host_sources.mask << 2) | (settings.input_usb_host ? 1U : 0U) |
           (settings.output_usb_host ? 2U : 0U);
}
void invalidate()
{
    port.accepting = false;
    ++port.epoch; // Never deliver partial/queued data from a previous session.
}
bool receive(const uint8_t *bytes, size_t length, void *)
{
    const uint32_t epoch = port.epoch.load();
    if (!port.accepting.load()) return true;
    while (length) {
        RxPacket packet{};
        packet.epoch = epoch;
        packet.sequence = ++port.sequence;
        packet.size = std::min(length, sizeof packet.data);
        memcpy(packet.data, bytes, packet.size);
        if (xQueueSend(port.rx, &packet, 0) != pdTRUE) ++port.dropped;
        bytes += packet.size;
        length -= packet.size;
    }
    return true;
}
void event(const cdc_acm_host_dev_event_data_t *event, void *)
{
    if (event->type == CDC_ACM_HOST_DEVICE_DISCONNECTED) {
        invalidate();
        port.disconnected = true;
    } else if (event->type == CDC_ACM_HOST_ERROR) {
        ++port.errors;
        // A failed transfer may have lost bytes. Break the framing sequence.
        ++port.sequence;
    }
}
void attached(usb_device_handle_t handle)
{
    const usb_device_desc_t *descriptor = nullptr;
    const usb_config_desc_t *configuration = nullptr;
    usb_device_info_t info{};
    if (usb_host_get_device_descriptor(handle, &descriptor) != ESP_OK ||
        usb_host_get_active_config_descriptor(handle, &configuration) != ESP_OK ||
        usb_host_device_info(handle, &info) != ESP_OK) return;
    UsbSerialDevice device{};
    device.vid = descriptor->idVendor; device.pid = descriptor->idProduct;
    device.usb_version = descriptor->bcdUSB; device.revision = descriptor->bcdDevice;
    device.device_class = descriptor->bDeviceClass; device.ep0_size = descriptor->bMaxPacketSize0;
    device.address = info.dev_addr;
    if (!usb_serial_identify(device, reinterpret_cast<const uint8_t *>(configuration),
                             configuration->wTotalLength)) {
        ESP_LOGW(TAG, "Unsupported USB device %04x:%04x", device.vid, device.pid);
        return;
    }
    ESP_LOGI(TAG, "Attached %04x:%04x %s interface %u", device.vid, device.pid,
             usb_serial_driver_name(device.driver), device.interface_number);
    xQueueOverwrite(port.devices, &device); // One directly connected device for now.
}
class SerialDevice {
    cdc_acm_dev_hdl_t handle = nullptr;
    UsbSerialDevice info{};
public:
    explicit operator bool() const { return handle != nullptr; }
    void reset() { if (handle) cdc_acm_host_close(handle); handle = nullptr; }
    esp_err_t open(const UsbSerialDevice &d)
    {
        info = d;
        cdc_acm_host_device_config_t config{};
        config.connection_timeout_ms = 250;
        config.in_buffer_size = 512; config.out_buffer_size = 512;
        config.event_cb = event; config.data_cb = receive; config.user_arg = &port;
        esp_err_t err;
        switch (d.driver) {
        case UsbSerialDriver::ch34x: err = ch34x_vcp_open(d.pid, d.interface_number, &config, &handle); break;
        case UsbSerialDriver::cp210x: err = cp210x_vcp_open(d.pid, d.interface_number, &config, &handle); break;
        case UsbSerialDriver::ftdi: err = ftdi_vcp_open(d.pid, d.interface_number, &config, &handle); break;
        default: err = cdc_acm_host_open(d.vid, d.pid, d.interface_number, &config, &handle); break;
        }
        if (err) return err;
        if (d.driver == UsbSerialDriver::pl2303) {
            int result = pl2303_initialize(d, [this](uint8_t type, uint8_t request,
                         uint16_t value, uint16_t index, uint16_t length, uint8_t *data) {
                return custom(type, request, value, index, length, data);
            });
            if (result) return result < 0 ? ESP_ERR_NOT_SUPPORTED : result;
        }
        if (d.driver == UsbSerialDriver::cp210x) {
            uint32_t flow[4] = {}; // No CTS/DSR/software handshaking.
            return custom(0x41, 0x13, 0, d.interface_number, sizeof flow, reinterpret_cast<uint8_t *>(flow));
        }
        if (d.driver == UsbSerialDriver::ftdi)
            return custom(0x40, 1, 0, d.interface_number + 1, 0, nullptr);
        return ESP_OK;
    }
    esp_err_t custom(uint8_t type, uint8_t request, uint16_t value, uint16_t index,
                     uint16_t length, uint8_t *data)
    {
        return cdc_acm_host_send_custom_request(handle, type, request, value, index, length, data);
    }
    esp_err_t control_lines(bool dtr, bool rts)
    {
        if (info.driver == UsbSerialDriver::pl2303 ||
            (info.vid == 0x1a86 && info.pid == 0x55d4))
            return custom(0x21, 0x22, unsigned(dtr) | (unsigned(rts) << 1), info.interface_number, 0, nullptr);
        return cdc_acm_host_set_control_line_state(handle, dtr, rts);
    }
    bool set_baud(unsigned rate)
    {
        cdc_acm_line_coding_t coding{};
        coding.dwDTERate = rate; coding.bDataBits = 8; // 8N1.
        esp_err_t err;
        if (info.driver == UsbSerialDriver::pl2303 ||
            (info.vid == 0x1a86 && info.pid == 0x55d4)) {
            uint8_t data[] = {uint8_t(rate), uint8_t(rate >> 8), uint8_t(rate >> 16),
                             uint8_t(rate >> 24), 0, 0, 8};
            err = custom(0x21, 0x20, 0, info.interface_number, sizeof data, data);
        } else err = cdc_acm_host_line_coding_set(handle, &coding);
        // Native CDC devices can legitimately omit line-coding support.
        if (err && !(info.driver == UsbSerialDriver::cdc && err == ESP_ERR_NOT_SUPPORTED)) {
            ESP_LOGW(TAG, "%s set baud %u: %s", usb_serial_driver_name(info.driver), rate, esp_err_to_name(err));
            ++port.errors;
            return false;
        }
        port.baud = rate;
        return true;
    }
    esp_err_t transmit(const char *data)
    {
        return cdc_acm_host_data_tx_blocking(handle, reinterpret_cast<const uint8_t *>(data), strlen(data), 100);
    }
};
void library_task(void *)
{
    for (;;) {
        uint32_t events = 0;
        esp_err_t err = usb_host_lib_handle_events(portMAX_DELAY, &events);
        if (err) { ++port.errors; vTaskDelay(pdMS_TO_TICKS(100)); }
        if (events & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) usb_host_device_free_all();
    }
}
void worker(void *)
{
    SerialDevice device;
    UsbSerialDevice selected{};
    bool have_device = false;
    uint32_t current_config = UINT32_MAX, sequence = 0;
    uint32_t previous_identity = 0;
    unsigned previous_baud = 0;
    uint64_t retry_at = 0;
    uint64_t presence_at = 0;
    UsbBaudDetector detector;
    UsbNmeaFramer framer;

    for (;;) {
        const uint64_t now = esp_timer_get_time() / 1000;
        if (port.disconnected.exchange(false)) {
            invalidate(); device.reset(); have_device = false; port.baud = 0; port.identity = 0;
            ESP_LOGI(TAG, "Device disconnected");
        }
        UsbSerialDevice arrival;
        if (xQueueReceive(port.devices, &arrival, 0) == pdTRUE) {
            // Hubs remain disabled. Future support needs one HostPort per interface
            // and address-aware opens instead of the single-device VID/PID API.
            invalidate(); device.reset(); framer.reset();
            port.disconnected = false;
            selected = arrival; have_device = true; retry_at = presence_at = 0;
            port.identity = (uint32_t(selected.vid) << 16) | selected.pid;
        }
        // CDC only reports disconnects for open interfaces. A port in power-only
        // mode still needs to forget unplugged devices before it is enabled.
        if (!device && have_device && now >= presence_at) {
            uint8_t addresses[1];
            int count = 0;
            if (usb_host_device_addr_list_fill(1, addresses, &count) == ESP_OK &&
                (!count || addresses[0] != selected.address)) {
                have_device = false; port.identity = 0; port.baud = 0;
            }
            presence_at = now + 500;
        }
        const uint32_t wanted = port.config.load();
        if (wanted != current_config) {
            invalidate(); device.reset(); framer.reset();
            current_config = wanted; retry_at = 0; port.baud = 0;
        }
        if (!(wanted & 3)) {
            port.state = power_only;
        } else if (!device && !have_device) {
            port.state = waiting;
        } else if (!device && now >= retry_at) {
            port.state = opening;
            invalidate(); framer.reset();
            esp_err_t open_error = device.open(selected);
            if (open_error == ESP_OK) {
                detector.start(wanted >> 11,
                    previous_identity == port.identity.load() ? previous_baud : 0, now);
                if (!device.set_baud(detector.baud())) open_error = ESP_FAIL;
                // Deassert both lines on UART bridges to avoid triggering ESP
                // auto-reset/boot circuits. Native CDC often needs DTR asserted.
                bool native = selected.driver == UsbSerialDriver::cdc &&
                              !(selected.vid == 0x1a86 && selected.pid == 0x55d4);
                esp_err_t err = device.control_lines(native, native);
                if (err && err != ESP_ERR_NOT_SUPPORTED) {
                    ESP_LOGW(TAG, "Control lines: %s", esp_err_to_name(err));
                    ++port.errors;
                }
                if (open_error == ESP_OK) {
                    port.accepting = !port.disconnected.load();
                    port.state = detector.ready() ? ready : detecting;
                    ESP_LOGI(TAG, "%s %04x:%04x, %u baud%s",
                        usb_serial_driver_name(selected.driver), selected.vid, selected.pid,
                        detector.baud(), detector.ready() ? "" : " (auto)");
                }
            }
            if (open_error != ESP_OK) {
                invalidate(); device.reset(); port.state = fault; ++port.errors;
                retry_at = now + 5000;
                ESP_LOGW(TAG, "Open/configure %04x:%04x failed: %s; retrying",
                         selected.vid, selected.pid, esp_err_to_name(open_error));
            }
        }

        RxPacket packet;
        // Bound each pass so disconnects/configuration changes and TX get time.
        for (int n = 0; n < 32 && xQueueReceive(port.rx, &packet, 0) == pdTRUE; ++n) {
            if (!device || !port.accepting || packet.epoch != port.epoch.load() ||
                current_config != port.config.load()) continue;
            if (packet.sequence != sequence + 1) framer.reset();
            sequence = packet.sequence;
            for (unsigned i = 0; i < packet.size; ++i) {
                auto result = framer.feed(packet.data[i]);
                if (result == UsbNmeaFramer::incomplete) continue;
                bool valid = result == UsbNmeaFramer::valid;
                if (detector.observe(valid)) {
                    previous_identity = port.identity.load(); previous_baud = detector.baud();
                    port.state = ready;
                    ESP_LOGI(TAG, "Auto baud locked at %u", detector.baud());
                }
                if (!valid || !detector.ready() || !(current_config & 1)) continue;
                Sentence sentence{};
                sentence.epoch = packet.epoch; sentence.config = current_config;
                strcpy(sentence.data, framer.line());
                ++port.received;
                if (xQueueSend(port.lines, &sentence, 0) != pdTRUE) ++port.dropped;
            }
        }
        if (device && port.accepting && detector.poll(now)) {
            invalidate(); framer.reset();
            if (!device.set_baud(detector.baud())) {
                device.reset(); port.state = fault; retry_at = now + 5000;
            } else {
                port.accepting = !port.disconnected.load();
                ESP_LOGI(TAG, "Auto baud trying %u", detector.baud());
            }
        }
        Sentence sentence;
        for (int n = 0; n < 4 && xQueueReceive(port.tx, &sentence, 0) == pdTRUE; ++n) {
            if (!device || !port.accepting || !detector.ready() ||
                sentence.epoch != port.epoch.load() || sentence.config != current_config ||
                current_config != port.config.load() || !(current_config & 2)) continue;
            esp_err_t err = device.transmit(sentence.data);
            if (err) {
                ++port.errors;
                // Do not retry a potentially partially transmitted sentence.
                ESP_LOGW(TAG, "USB transmit: %s", esp_err_to_name(err));
            } else ++port.transmitted;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
} // namespace

void usb_host_serial_setup()
{
    port.config = config_snapshot();
    if (!extio_set(EXTIO_ENA_USB, true)) {
        port.state = fault;
        ESP_LOGE(TAG, "Cannot enable USB host 5 V");
        return;
    }
    port.devices = xQueueCreate(1, sizeof(UsbSerialDevice));
    port.rx = xQueueCreate(24, sizeof(RxPacket));
    port.lines = xQueueCreate(16, sizeof(Sentence));
    port.tx = xQueueCreate(8, sizeof(Sentence));
    if (!port.devices || !port.rx || !port.lines || !port.tx) {
        port.state = fault;
        ESP_LOGE(TAG, "Cannot allocate USB queues");
        return;
    }
    usb_host_config_t config{};
    config.intr_flags = ESP_INTR_FLAG_LEVEL1;
    esp_err_t err = usb_host_install(&config);
    if (err) {
        port.state = fault;
        ESP_LOGE(TAG, "Host install: %s", esp_err_to_name(err));
        return;
    }
    if (xTaskCreate(library_task, "usb_events", 3072, nullptr, 5, nullptr) != pdPASS) {
        port.state = fault; ESP_LOGE(TAG, "Cannot start USB event task"); return;
    }
    cdc_acm_host_driver_config_t cdc{};
    cdc.driver_task_stack_size = 4096;
    cdc.driver_task_priority = 5;
    cdc.xCoreID = tskNO_AFFINITY;
    cdc.new_dev_cb = attached;
    err = cdc_acm_host_install(&cdc);
    if (err) {
        port.state = fault;
        ESP_LOGE(TAG, "CDC install: %s", esp_err_to_name(err));
        return;
    }
    if (xTaskCreate(worker, "usb_serial", 6144, nullptr, 4, nullptr) != pdPASS) {
        port.state = fault; ESP_LOGE(TAG, "Cannot start USB serial task");
    }
}
void usb_host_serial_poll()
{
    const uint32_t config = config_snapshot();
    port.config = config;
    if (!port.lines) return;
    Sentence sentence;
    for (int n = 0; n < 16 && xQueueReceive(port.lines, &sentence, 0) == pdTRUE; ++n)
        if ((config & 1) && port.accepting && sentence.epoch == port.epoch.load() &&
            sentence.config == config)
            serial_receive_nmea(sentence.data, SerialNmeaPort::usb_host);
}
bool usb_host_serial_write(const char *line)
{
    uint32_t config = port.config.load();
    const uint32_t epoch = port.epoch.load();
    if (!port.tx || !(config & 2) || port.state != ready || !port.accepting ||
        !usb_nmea_valid(line)) return false;
    Sentence sentence{};
    sentence.epoch = epoch; sentence.config = config;
    size_t length = strlen(line);
    while (length && (line[length-1] == '\r' || line[length-1] == '\n')) --length;
    memcpy(sentence.data, line, length);
    sentence.data[length++] = '\r'; sentence.data[length++] = '\n';
    sentence.data[length] = 0;
    if (xQueueSend(port.tx, &sentence, 0) == pdTRUE) return true;
    ++port.dropped;
    return false;
}
std::string usb_host_serial_status()
{
    char text[240];
    uint32_t id = port.identity.load();
    snprintf(text, sizeof text, "%s; device %04x:%04x; baud %u; rx %u tx %u dropped %u errors %u",
        state_names[port.state.load()], unsigned(id >> 16), unsigned(id & 0xffff),
        unsigned(port.baud.load()), unsigned(port.received.load()), unsigned(port.transmitted.load()),
        unsigned(port.dropped.load()), unsigned(port.errors.load()));
    return text;
}
#else
void usb_host_serial_setup() {}
void usb_host_serial_poll() {}
bool usb_host_serial_write(const char *) { return false; }
std::string usb_host_serial_status() { return "USB host hardware is not available in this build"; }
#endif
