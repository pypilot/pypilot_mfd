/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#if !defined(__linux__)
static uint8_t *framebuffers[3];
static int vsynccount;

#define DRAW_LCD_PIXEL_CLOCK_HZ     (18 * 1000 * 1000)
#define DRAW_PIN_NUM_HSYNC -1
#define DRAW_PIN_NUM_VSYNC -1
#define DRAW_PIN_NUM_DE hardware.rgb_de
#define DRAW_PIN_NUM_PCLK hardware.rgb_pclk
#define DRAW_PIN_NUM_DATA0 hardware.rgb_data[0]
#define DRAW_PIN_NUM_DATA1 hardware.rgb_data[1]
#define DRAW_PIN_NUM_DATA2 hardware.rgb_data[2]
#define DRAW_PIN_NUM_DATA3 hardware.rgb_data[3]
#define DRAW_PIN_NUM_DATA4 hardware.rgb_data[4]
#define DRAW_PIN_NUM_DATA5 hardware.rgb_data[5]
#define DRAW_PIN_NUM_DATA6 hardware.rgb_data[6]
#define DRAW_PIN_NUM_DATA7 hardware.rgb_data[7]
#define DRAW_PIN_NUM_DISP_EN        -1

#define DRAW_LCD_NUM_FB             3

#include <stdio.h>
#include <string.h>
#include "sdkconfig.h"
#include "rtc_wdt.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_timer.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_rgb.h"
#include "driver/gpio.h"
#include "esp_err.h"
#include "esp_log.h"

// we use two semaphores to sync the VSYNC event and the LVGL task, to avoid potential tearing effect

static bool IRAM_ATTR example_on_vsync_event(esp_lcd_panel_handle_t panel, const esp_lcd_rgb_panel_event_data_t *event_data, void *user_data)  
{
    vsynccount++;
    return pdTRUE;
}
static esp_lcd_panel_handle_t panel_handle = NULL;
#endif

// Palette ramps are rebuilt only when the selected scheme changes.
static std::string last_color_scheme;
static uint32_t last_color_revision;
static uint8_t rgb_background;
static inline void rgb_blend_span(uint8_t *pixels,int count,uint8_t source,uint8_t coverage)
{
    const unsigned rbase=(coverage<<6)|((source&0xe0)>>2);
    const unsigned gbase=(coverage<<6)|((source&0x1c)<<1);
    const unsigned bbase=(coverage<<4)|((source&3)<<2);
    for(int i=0;i<count;++i) {
        const uint8_t old=pixels[i];
        pixels[i]=(color_coverage.rg[rbase|(old>>5)]<<5) |
                  (color_coverage.rg[gbase|((old>>2)&7)]<<2) |
                   color_coverage.b[bbase|(old&3)];
    }
}
void rgb_draw_setup(int r)
{
    rotation = r;

#ifndef __linux__
    printf("draw: Install RGB LCD panel driver\n");
    esp_lcd_rgb_panel_config_t panel_config = {
        .clk_src = LCD_CLK_SRC_DEFAULT,
        .timings = {
            .pclk_hz = DRAW_LCD_PIXEL_CLOCK_HZ,
            .h_res = static_cast<uint32_t>(RGB_LCD_WIDTH),
            .v_res = static_cast<uint32_t>(RGB_LCD_HEIGHT),
            // The following parameters should refer to LCD spec
            .hsync_pulse_width = 8,
            .hsync_back_porch = 4,
            .hsync_front_porch = 8,
            .vsync_pulse_width = 4,
            .vsync_back_porch = 16,
            .vsync_front_porch = 16,
            .flags =
            {
                .hsync_idle_low = false,
                .vsync_idle_low = false,
                .de_idle_high = false,
                .pclk_active_neg = true,
                .pclk_idle_high = false,
            },
            //.flags.pclk_active_neg = true,
            //.flags.de_idle_high = true,
            //.flags.pclk_idle_high = true,
        },
        .data_width = 8, // RGB332 in parallel mode
        .bits_per_pixel = 8,
        .num_fbs = DRAW_LCD_NUM_FB,
        .bounce_buffer_size_px = 0,//16*RGB_LCD_WIDTH,
        .sram_trans_align = 0,
        .psram_trans_align = 64,

        .hsync_gpio_num = DRAW_PIN_NUM_HSYNC,
        .vsync_gpio_num = DRAW_PIN_NUM_VSYNC,
        .de_gpio_num = DRAW_PIN_NUM_DE,
        .pclk_gpio_num = DRAW_PIN_NUM_PCLK,
        .disp_gpio_num = DRAW_PIN_NUM_DISP_EN,
        .data_gpio_nums = {
            DRAW_PIN_NUM_DATA0,
            DRAW_PIN_NUM_DATA1,
            DRAW_PIN_NUM_DATA2,
            DRAW_PIN_NUM_DATA3,
            DRAW_PIN_NUM_DATA4,
            DRAW_PIN_NUM_DATA5,
            DRAW_PIN_NUM_DATA6,
            DRAW_PIN_NUM_DATA7,
        },
        .flags = {
            .disp_active_low = (uint32_t)NULL,
            .refresh_on_demand = false,
            .fb_in_psram = true,
            .double_fb = false,
            .no_fb = false,
            .bb_invalidate_cache = (uint32_t)NULL,
        }
    };
    ESP_ERROR_CHECK(esp_lcd_new_rgb_panel(&panel_config, &panel_handle));

    printf("draw: Register event callbacks\n");
    esp_lcd_rgb_panel_event_callbacks_t cbs = {
        .on_color_trans_done = nullptr,
        .on_vsync = example_on_vsync_event,
        .on_bounce_empty = 0,
        .on_bounce_frame_finish = 0,
    };
    ESP_ERROR_CHECK(esp_lcd_rgb_panel_register_event_callbacks(panel_handle, &cbs, NULL));

    printf("draw: Initialize RGB LCD panel\n");
    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel_handle));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel_handle));

    ESP_ERROR_CHECK(esp_lcd_rgb_panel_get_frame_buffer(panel_handle, 3, (void**)&framebuffers[0], (void**)&framebuffers[1], (void**)&framebuffers[2]));
    framebuffer = framebuffers[0];

    printf("got the framebuffers %p %p %p\n", framebuffers[0], framebuffers[1], framebuffers[2]);
    
#if 0
    printf("SETTING GPIO HIGH\n");
    extio_set(EXTIO_DISP);
#endif

    memset(framebuffers[0], 0, RGB_LCD_HEIGHT*RGB_LCD_WIDTH);
    memset(framebuffers[1], 0, RGB_LCD_HEIGHT*RGB_LCD_WIDTH);
    memset(framebuffers[2], 0, RGB_LCD_HEIGHT*RGB_LCD_WIDTH);
#else
    // emulation on linux
    //framebuffers[0] = (uint8_t*)malloc(RGB_LCD_WIDTH*RGB_LCD_HEIGHT);
    //framebuffers[1] = (uint8_t*)malloc(RGB_LCD_WIDTH*RGB_LCD_HEIGHT);
    //framebuffers[2] = (uint8_t*)malloc(RGB_LCD_WIDTH*RGB_LCD_HEIGHT);
    framebuffer = (uint8_t*)malloc(RGB_LCD_WIDTH*RGB_LCD_HEIGHT); //framebuffers[0];
#endif
}

static void rgb_putpixel(int x, int y, uint8_t c)
{    
    if(x < 0 || y < 0 || x >= RGB_LCD_WIDTH || y >= RGB_LCD_HEIGHT)
        return;
    if(c >= GRAYS) {
        printf("rgb_putpixel gradient out of range %d\n", c);
        return;
    }
    if(c == 0) // nothing to do
        return;

    auto &pixel=framebuffer[RGB_LCD_WIDTH*y+x];
    if(c == GRAYS-1)pixel=palette[color][GRAYS-1];
    else pixel=color_blend332(palette[color][GRAYS-1],pixel,c);
}

static inline void rgb_draw_scanline(int x, int y, int value, int count) {
    // easy with 8bpp each byte is a pixel
    memset(framebuffer + RGB_LCD_WIDTH*y+x, value, count);
}

static inline void rgb_invert_scanline(int x, int y, int count)
{
    for(int x0 = x; x0<x+count; x0++)
        framebuffer[RGB_LCD_WIDTH*y+x0] = ~framebuffer[RGB_LCD_WIDTH*y+x0];
}

void rgb_draw_clear(bool display_on)
{
    const std::string &scheme=settings.color_scheme;
    const auto revision=color_schemes_revision();
    if(scheme != last_color_scheme || revision != last_color_revision) {
        const auto base=color_scheme_colors(scheme);
        uint8_t foreground[COLOR_COUNT];
        color_resolve_rgb332(base.data(),foreground);
        rgb_background=foreground[DISPLAY_BACKGROUND_COLOR];
        for(int i=0;i<COLOR_COUNT;++i)
            for(int coverage=0;coverage<GRAYS;++coverage)
                palette[i][coverage]=color_blend332(foreground[i],foreground[color_roles[i].background],coverage);
        last_color_scheme=scheme;
        last_color_revision=revision;
    }
#ifndef __linux__
    extio_set(EXTIO_DISP, display_on);
    extio_set(EXTIO_BL,   display_on); // enable backlight driver
#endif
    memset(framebuffer, display_on?rgb_background:0, RGB_LCD_WIDTH*RGB_LCD_HEIGHT);
}


#ifndef __linux__
//static uint32_t t0start;
void rgb_draw_send_buffer()
{
    //    uint32_t t1 = esp_timer_get_time();
    esp_lcd_panel_draw_bitmap(panel_handle, 0, 0, RGB_LCD_WIDTH, RGB_LCD_HEIGHT, framebuffer);
        
    //    uint32_t t2 = esp_timer_get_time();

    if(framebuffer == framebuffers[0])
        framebuffer = framebuffers[1];
    else if(framebuffer == framebuffers[1])
        framebuffer = framebuffers[2];
    else
        framebuffer = framebuffers[0];
        
    //printf("frame %d %lu %lu\n", vsynccount, t1-t0start, t2-t1);
    vsynccount=0;
    //    t0start = esp_timer_get_time();
}
#endif

#ifdef __linux__
void rgb_draw_send_buffer() {}
#endif
