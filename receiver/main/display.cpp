/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include <stdio.h>
#include <math.h>
#include <algorithm>

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <sdkconfig.h>

#ifdef CONFIG_IDF_TARGET_ESP32C6
#include "receiver_st7789.h"
#else
#include <TFT_eSPI.h>
#endif

#include "settings.h"
#include "display.h"
#include "utils.h"
#include "sensors.h"

#define TAG "display"

#ifdef CONFIG_IDF_TARGET_ESP32C6
static ReceiverST7789 tft;
static lgfx::LGFX_Sprite dsp(&tft);
static constexpr uint8_t black = 0, white = 1, green = 2, red = 3;
static constexpr auto label_font = &lgfx::fonts::Font4;
static constexpr auto speed_font = &lgfx::fonts::Font6;
#else
static TFT_eSPI tft;
static TFT_eSprite dsp(&tft);
static constexpr uint16_t black = TFT_BLACK, white = TFT_WHITE, green = TFT_GREEN, red = TFT_RED;
static constexpr int label_font = 4;
static constexpr int speed_font = 6;
#endif
static bool display_ready;

std::string display_get_item_label(display_item_e item)
{
    return "<item label>";
}

static uint64_t last_wind_time;
void display_data_update(display_item_e item, float value, data_source_e)
{
    if(item == WIND_SPEED)
        last_wind_time = esp_timer_get_time();
}

bool display_data_get(display_item_e item, float &value, std::string &source, uint64_t &time)
{
    time = 0;
    value = 0;
    source = "";

    return false;
}

void display_setup()
{
#ifdef CONFIG_IDF_TARGET_ESP32C6
    gpio_set_level(tft.radio_cs, 1);
    gpio_set_direction(tft.radio_cs, GPIO_MODE_OUTPUT);
    gpio_set_level(tft.backlight, 0);
    gpio_set_direction(tft.backlight, GPIO_MODE_OUTPUT);
    if (!tft.init()) {
        ESP_LOGE(TAG, "ST7789 initialization failed");
        return;
    }
    // Four colors need 19,200 bytes at 240x320, leaving RAM for Wi-Fi.
    dsp.setColorDepth(2);
#else
    tft.init();
#endif
    if (!dsp.createSprite(tft.width(), tft.height())) {
        ESP_LOGE(TAG, "Cannot allocate %dx%d display buffer (largest free block %u)",
                 tft.width(), tft.height(), heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
        return;
    }
#ifdef CONFIG_IDF_TARGET_ESP32C6
    dsp.setPaletteColor(black, 0, 0, 0);
    dsp.setPaletteColor(white, 255, 255, 255);
    dsp.setPaletteColor(green, 0, 255, 0);
    dsp.setPaletteColor(red, 255, 0, 0);
    tft.fillScreen(0);
    gpio_set_level(tft.backlight, 1);
#endif
    ESP_LOGI(TAG, "ST7789 display %dx%d", tft.width(), tft.height());
    display_ready = true;
}

void display_poll()
{
    if (!display_ready)
        return;

    const int width = dsp.width(), height = dsp.height();
    const int pitch_y = height - 26, roll_y = pitch_y - 26, speed_y = roll_y - 48;
    const int cx = width / 2;
    const int radius = std::min((width - 1) / 2, (speed_y - 2) / 2);
    const int cy = radius;

    dsp.fillScreen(black);
    dsp.drawCircle(cx, cy, radius, white);
    dsp.setTextColor(green, black);
    char buf[24];
    static int blink;
    bool wind_recent = last_wind_time && esp_timer_get_time() - last_wind_time <= 1000000;
    blink = wind_recent ? (blink + 1) % 5 : 0;
    if (wind_recent && lpwind_dir >= 0) {
        float angle = deg2rad(lpwind_dir);
        float sx = sinf(angle), sy = cosf(angle);
        int dx = 4 * sy, dy = 4 * sx;
        dsp.fillTriangle(cx - dx, cy - dy, cx + (radius - 3) * sx,
                         cy - (radius - 3) * sy, cx + dx, cy + dy, white);

        // Put the heading on the opposite side of the dial from the pointer.
        static float offset_x, offset_y;
        offset_x = (15 * offset_x - radius * 0.46f * sx) / 16;
        offset_y = (15 * offset_y + radius * 0.30f * sy) / 16;
        snprintf(buf, sizeof buf, "%03d", (int)roundf(lpwind_dir));
        dsp.drawString(buf, cx + offset_x - dsp.textWidth(buf, label_font) / 2,
                       cy + offset_y - 13, label_font);
    }

    snprintf(buf, sizeof buf, "%04.1f", wind_knots);
    dsp.drawString(buf, 0, speed_y, speed_font);

    float roll = rad2deg(atan2f(accel_x, accel_z));
    float pitch = rad2deg(-atan2f(accel_y, accel_z));
    int bar = std::isfinite(roll) ? std::clamp((int)(roll * cx / 90), -cx, cx) : 0;
    dsp.fillRect(cx - std::max(bar, 0), roll_y, abs(bar), 26, green);

    dsp.setTextColor(red);
    if (std::isfinite(roll)) snprintf(buf, sizeof buf, "roll %.0f", fabsf(roll));
    else snprintf(buf, sizeof buf, "roll --");
    dsp.drawString(buf, cx - dsp.textWidth(buf, label_font) / 2, roll_y, label_font);
    if (std::isfinite(pitch)) snprintf(buf, sizeof buf, "pitch %.0f", pitch);
    else snprintf(buf, sizeof buf, "pitch --");
    dsp.drawString(buf, cx - dsp.textWidth(buf, label_font) / 2, pitch_y, label_font);
    if (blink > 2)
        dsp.fillRect(width - 5, height - 5, 5, 5, green);

    dsp.pushSprite(0, 0);
}
