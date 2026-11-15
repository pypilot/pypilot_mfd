/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include <Wire.h>
#include <esp_psram.h>
#include <esp_log.h>
#include "extio.h"
#include "hardware.h"

static const char *TAG = "extio";
static bool expander_ready;
static uint8_t confirmed_outputs;

static void controller_error(const char *message)
{
    static int64_t last_error = -5000000;
    const int64_t now = esp_timer_get_time();
    if (now - last_error >= 5000000) {
        ESP_LOGE(TAG, "%s (required TCA9535 at 0x%02x)", message,
                 hardware.expander_address);
        last_error = now;
    }
}

static bool write_register(uint8_t reg, uint8_t value)
{
    Wire.beginTransmission(hardware.expander_address);
    Wire.write(reg);
    Wire.write(value);
    return Wire.endTransmission() == 0;
}

bool extio_set(uint8_t mask, bool on)
{
    uint8_t next = confirmed_outputs;
    bool uses_expander = false;
    for (int i = 0; i < 8; ++i) {
        if (!(mask & (1U << i)))
            continue;
        const auto &output = hardware.outputs[i];
        if (output.driver == output_driver::gpio && output.pin >= 0) {
            digitalWrite(output.pin, on);
        } else if (output.driver == output_driver::tca9535) {
            uses_expander = true;
            if (on)
                next |= 1U << output.pin;
            else
                next &= ~(1U << output.pin);
        }
    }
    if (!uses_expander)
        return true;
    if (!expander_ready) {
        controller_error("Output unavailable: controller was not initialized");
        return false;
    }
    if (next == confirmed_outputs)
        return true;
    if (!write_register(0x02, next)) {
        controller_error("Output write failed");
        return false;
    }
    // Only suppress repeated writes after the controller acknowledged them.
    confirmed_outputs = next;
    return true;
}

bool extio_clr(uint8_t mask) { return extio_set(mask, false); }

void extio_hold(uint8_t mask)
{
    for (int i = 0; i < 8; ++i) {
        const auto &output = hardware.outputs[i];
        if ((mask & (1U << i)) && output.driver == output_driver::gpio && output.pin >= 0)
            gpio_hold_en(static_cast<gpio_num_t>(output.pin));
    }
}

void extio_poll()
{
    if (!expander_ready)
        return;
    static int64_t last_poll;
    const int64_t now = esp_timer_get_time();
    if (now - last_poll < 1000000)
        return;
    last_poll = now;

    Wire.beginTransmission(hardware.expander_address);
    Wire.write(0x01); // input port 1, including PWR_GOOD
    if (Wire.endTransmission() || Wire.requestFrom(hardware.expander_address, uint8_t(1)) != 1) {
        controller_error("Input read failed");
        return;
    }
    const uint8_t status = Wire.read();
    float voltage = 0;
    if (hardware.backlight_sense >= 0)
        voltage = analogRead(hardware.backlight_sense) * 2.54f / 4096 * 206.8f / 6.8f;
    ESP_LOGD(TAG, "power good %02x, backlight %.2f V", status, voltage);
}

void extio_setup()
{
    const size_t psram_bytes = esp_psram_get_size();
    hardware = hardware_defaults(psram_bytes);
    ESP_LOGI(TAG, "%s defaults, %u MiB PSRAM", hardware_is_rgb() ? "RGB" : "JLX256160",
             unsigned(psram_bytes / (1024 * 1024)));
    if (psram_bytes != 2 * 1024 * 1024 && psram_bytes != 8 * 1024 * 1024)
        ESP_LOGW(TAG, "Unexpected PSRAM capacity; using monochrome defaults");

    expander_ready = false;
    confirmed_outputs = 0;
    for (const auto &output : hardware.outputs) {
        if (output.driver == output_driver::gpio && output.pin >= 0) {
            gpio_hold_dis(static_cast<gpio_num_t>(output.pin));
            digitalWrite(output.pin, LOW);
            pinMode(output.pin, OUTPUT);
        }
    }

    // Both S3 designs share this bus. Initialize it before any peripheral probe.
    if (!Wire.begin(hardware.i2c_sda, hardware.i2c_scl, 100000)) {
        ESP_LOGE(TAG, "I2C bus initialization failed");
        return;
    }
    if (!hardware.expander_address)
        return;

    Wire.beginTransmission(hardware.expander_address);
    if (Wire.endTransmission() != 0) {
        controller_error("Controller missing");
        return;
    }
    // Establish low outputs before switching the pins from inputs to outputs.
    if (!write_register(0x02, 0) || !write_register(0x06, 0)) {
        controller_error("Controller initialization failed");
        return;
    }
    expander_ready = true;
    ESP_LOGI(TAG, "TCA9535 detected at 0x%02x", hardware.expander_address);
}
