/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include "platform.h"
#include "hardware.h"
#include "extio.h"

static uint8_t outputs;
static const char *names[] = {"LED", "DISP", "BL", "ENA_USB",
                              "ENA_NMEA0", "ENA_NMEA1", "ENA_NMEA2", "ENA_NMEA"};

void extio_setup()
{
    hardware = hardware_defaults((host_options.rgb ? 8 : 2) * 1024 * 1024);
    outputs = 0;
    linux_trace("profile %s, %dx%d", host_options.rgb ? "rgb" : "mono",
                hardware.width, hardware.height);
}
bool extio_set(uint8_t mask, bool on)
{
    for (int i = 0; i < 8; ++i) {
        if (!(mask & (1U << i))) continue;
        const auto &output = hardware.outputs[i];
        if (output.driver == output_driver::none) continue;
        bool old = outputs & (1U << i);
        if (on) outputs |= 1U << i;
        else outputs &= ~(1U << i);
        if (old != on)
            linux_trace("%s %s%d = %d", names[i],
                        output.driver == output_driver::gpio ? "GPIO" : "TCA9535.P0.",
                        output.pin, int(on));
    }
    return true;
}
bool extio_clr(uint8_t mask) { return extio_set(mask, false); }
void extio_hold(uint8_t mask)
{
    for (int i = 0; i < 8; ++i)
        if ((mask & (1U << i)) && hardware.outputs[i].driver != output_driver::none)
            linux_trace("%s held at %d", names[i], int(bool(outputs & (1U << i))));
}
void extio_poll() {}
