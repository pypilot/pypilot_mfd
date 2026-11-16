/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include <cassert>
#include <cstdlib>
#include <cstring>
#include "draw.h"
#include "extio.h"

extern uint8_t *framebuffer;

static unsigned pixel(int x, int y)
{
    const int i = y * hardware.width + x;
    return hardware_is_rgb() ? framebuffer[i] : (framebuffer[i/4] >> (2*(i%4))) & 3;
}

int main(int argc, char **argv)
{
    const auto mono = hardware_defaults(2 * 1024 * 1024);
    const auto rgb = hardware_defaults(8 * 1024 * 1024);
    assert(mono.outputs[0].driver == output_driver::gpio && mono.outputs[0].pin == 11);
    assert(mono.outputs[7].pin == 14 && mono.expander_address == 0);
    assert(mono.spi_sck == 4 && mono.spi_mosi == 2 && mono.lcd_reset == 48);
    assert(mono.buzzer[0] == 12 && mono.buzzer[1] == 13);
    assert(rgb.outputs[0].driver == output_driver::tca9535 && rgb.expander_address == 0x24);
    assert(rgb.outputs[4].pin == 6 && rgb.outputs[6].pin == 4);
    assert(rgb.buzzer[0] == 4 && rgb.buzzer[1] == 8 && rgb.rgb_pclk == 21);
    assert(mono.rs422[0].tx == -1 && rgb.rs422[0].tx == -1);
    assert(mono.rs422[1].tx == 17 && mono.rs422[1].rx == 16 && !mono.rs422[1].enable);
    assert(rgb.rs422[1].tx == 17 && rgb.rs422[1].rx == 16 && rgb.rs422[1].enable == EXTIO_ENA_NMEA2);
    assert(mono.keys[1] == 6 && rgb.keys[1] == 6);
    assert(mono.i2c_sda == 40 && rgb.i2c_scl == 41);
    assert(hardware_defaults(0).display == display_driver::jlx256160);

    hardware = argc > 1 && std::strcmp(argv[1], "rgb") == 0 ? rgb : mono;
    draw_setup(0);
    const auto allocated = framebuffer;
    draw_setup(2);
    assert(framebuffer == allocated);
    draw_setup(0);
    const unsigned white = hardware_is_rgb() ? 255 : 3;
    // Check packed-pixel edges, narrow rectangles, and untouched neighbours.
    for (int x = 0; x < 8; ++x) {
        for (int width = 1; width < 10; ++width) {
            draw_clear(true);
            draw_color(WHITE);
            draw_box(x, 2, width, 1);
            for (int i = 0; i < 20; ++i)
                assert(pixel(i, 2) == (i >= x && i < x + width ? white : 0));
            draw_box(x, 2, width, 1, true);
            for (int i = 0; i < 20; ++i) assert(pixel(i, 2) == 0);
        }
    }
    draw_clear(true);
    draw_color(WHITE);
    draw_box(hardware.width-1, hardware.height-1, 1, 1);
    assert(pixel(hardware.width-1, hardware.height-1) == white);
    draw_clear(true);
    draw_color(RED);
    draw_box(0, 0, 1, 1);
    assert(pixel(0, 0) == (hardware_is_rgb() ? 0xe0 : 3));
    // Large circles take different paths for packed grayscale and RGB332.
    draw_circle(hardware.width/2, hardware.height/2, 35, 4);
    draw_circle(0, 0, 40, 3);
    draw_triangle(-10, 0, 30, 50, 10, -10);
    int font_height = hardware_is_rgb() ? 30 : 13;
    assert(draw_set_font(font_height));
    draw_text(5, 5, "MFD 123");
    free(framebuffer);
}
