/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#pragma once

#include <cstddef>
#include <cstdint>

constexpr int JLX_LCD_WIDTH = 256, JLX_LCD_HEIGHT = 160;
constexpr int RGB_LCD_WIDTH = 800, RGB_LCD_HEIGHT = 480;

enum class display_driver { jlx256160, rgb332 };
enum class output_driver { none, gpio, tca9535 };

struct hardware_output {
    output_driver driver = output_driver::none;
    int pin = -1; // GPIO number or TCA9535 port-0 bit
};

struct hardware_serial {
    int tx = -1, rx = -1; // -1: no transceiver fitted; never claim LCD pins
    uint8_t enable = 0; // optional per-port EXTIO load switch
};

// Resolved once at startup, before any board-specific pins are used. Future
// read-only NVS overrides belong here, independently of user settings.
struct hardware_config {
    display_driver display = display_driver::jlx256160;
    int width = JLX_LCD_WIDTH, height = JLX_LCD_HEIGHT;
    int i2c_sda = 40, i2c_scl = 41;
    uint8_t expander_address = 0; // nonzero means this controller is REQUIRED
    hardware_output outputs[8]; // indexed by the EXTIO_* logical mask bits
    hardware_serial rs422[2]; // UART1 and UART2 respectively
    int keys[4] = {5, 6, 7, 0};
    int buzzer[2] = {12, 13};
    int backlight = 42;
    int photo_resistor = 1;
    int backlight_sense = -1;
    int spi_sck = 4, spi_miso = 15, spi_mosi = 2;
    int lcd_cs = 45, lcd_rs = 3, lcd_reset = 48;
    int rgb_de = 45, rgb_pclk = 21;
    int rgb_data[8] = {13, 14, 10, 11, 12, 3, 46, 9};
};

hardware_config hardware_defaults(size_t psram_bytes);
extern hardware_config hardware;

inline bool hardware_is_rgb() { return hardware.display == display_driver::rgb332; }
