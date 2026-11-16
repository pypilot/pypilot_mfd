/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include "hardware.h"
#include "extio.h"

hardware_config hardware_defaults(size_t psram_bytes)
{
    hardware_config config;
    // Both schematics use TX2/RX2 for the fitted isolated RS422 transceiver.
    config.rs422[1] = {17, 16, 0};
    if (psram_bytes == 8 * 1024 * 1024) {
        // RGB prototype: schematics/color_schematic/lcdtest.kicad_sch.
        config.display = display_driver::rgb332;
        config.width = RGB_LCD_WIDTH;
        config.height = RGB_LCD_HEIGHT;
        config.expander_address = 0x24;
        config.buzzer[0] = 4;
        config.buzzer[1] = 8;
        config.backlight_sense = 18;
        config.rs422[1].enable = EXTIO_ENA_NMEA2;
        // Logical NMEA0/1/2 enables are wired to P06/P05/P04 respectively.
        const int bits[8] = {0, 1, 2, 3, 6, 5, 4, 7};
        for (int i = 0; i < 8; ++i)
            config.outputs[i] = {output_driver::tca9535, bits[i]};
    } else {
        // S3 monochrome: pypilot_mfd/schematic/pypilot_mfd.kicad_sch.
        config.outputs[0] = {output_driver::gpio, 11}; // PWR_LED
        config.outputs[7] = {output_driver::gpio, 14}; // RS422_PWR
    }
    return config;
}

hardware_config hardware = hardware_defaults(0);
