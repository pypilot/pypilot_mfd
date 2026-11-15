/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include "Arduino.h"
#include "driver/ledc.h"

#include "settings.h"
#include "hardware.h"

static uint64_t buzzer_timeout;
static int buzzer_pattern;

#define BUZZERA hardware.buzzer[0]
#define BUZZERB hardware.buzzer[1]

void buzzer_buzz(int freq, int duration, int pattern)
{
    if(BUZZERA >= 0 && BUZZERB >= 0) {
        if(buzzer_timeout) {
            ESP_ERROR_CHECK(ledc_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 0));
            ESP_ERROR_CHECK(ledc_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1, 0));
        }
            
        ledc_timer_config_t ledc_timer = {
            .speed_mode       = LEDC_LOW_SPEED_MODE,
            .duty_resolution  = LEDC_TIMER_10_BIT,
            .timer_num        = LEDC_TIMER_0,
            .freq_hz          = (uint32_t)freq,
            .clk_cfg          = LEDC_AUTO_CLK,
            .deconfigure      = false,
        };

        ESP_ERROR_CHECK(ledc_timer_config(&ledc_timer));

        // Prepare and then apply the LEDC PWM channel configuration
        ledc_channel_config_t ledc_channel_a = {
            .gpio_num       = BUZZERA,
            .speed_mode     = LEDC_LOW_SPEED_MODE,
            .channel        = LEDC_CHANNEL_0,
            .intr_type      = LEDC_INTR_DISABLE,
            .timer_sel      = LEDC_TIMER_0,
            .duty           = 0, // Set duty to 0%
            .hpoint         = 0,
            .sleep_mode     = LEDC_SLEEP_MODE_NO_ALIVE_NO_PD,
            .flags = 0,
        };
        ESP_ERROR_CHECK(ledc_channel_config(&ledc_channel_a));
        ledc_channel_config_t ledc_channel_b = {
            .gpio_num       = BUZZERB,
            .speed_mode     = LEDC_LOW_SPEED_MODE,
            .channel        = LEDC_CHANNEL_1,
            .intr_type      = LEDC_INTR_DISABLE,
            .timer_sel      = LEDC_TIMER_0,
            .duty           = 0, // Set duty to 0%
            .hpoint         = 0,
            .sleep_mode     = LEDC_SLEEP_MODE_NO_ALIVE_NO_PD,
            .flags = 0,
        };
        ESP_ERROR_CHECK(ledc_channel_config(&ledc_channel_b));
    }

    buzzer_timeout = esp_timer_get_time() + duration*1000;
    buzzer_pattern = pattern;
}

void buzzer_poll()
{
    int d = settings.buzzer_volume;

    if(!buzzer_timeout)
        return;

    if(buzzer_timeout < esp_timer_get_time()) {
        buzzer_timeout = 0;
        if(BUZZERA >= 0 && BUZZERB >= 0) {
            ESP_ERROR_CHECK(ledc_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 0));
            ESP_ERROR_CHECK(ledc_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1, 0));
        }
        return;
    }

    d = d ? 10+3*d*sqrtf(d) : 0; // map volume to pwm duty

    uint32_t millis = esp_timer_get_time() / 1000;
    switch(buzzer_pattern) {
    case 0:                          break;  // always on
    case 1: if(millis % 400 > 200) d = 0; break;
    case 2: if(millis % 600 > 200) d = 0; break;
    case 3: if(millis % 300 > 100) d = 0; break;
    }

    if(BUZZERA >= 0 && BUZZERB >= 0) {
        ESP_ERROR_CHECK(ledc_set_duty_with_hpoint(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, d, 0));
        // Update duty to apply the new value
        ESP_ERROR_CHECK(ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0));

        // Use both channels if loud, and stop the second during quiet phases.
        ESP_ERROR_CHECK(ledc_set_duty_with_hpoint(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1,
                                                d > 50 ? d : 0, d));
        ESP_ERROR_CHECK(ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1));
    }
}
