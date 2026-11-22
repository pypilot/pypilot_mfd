/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include "Arduino.h"

#include "settings.h"
#include "display.h"
#include "draw.h"
#include "menu.h"
#include "keys.h"
#include "buzzer.h"
#include "extio.h"
#include "wireless.h"

enum keys { KEY_PAGE_UP,
            KEY_MENU,
            KEY_PAGE_DOWN,
            KEY_PWR,
            KEY_COUNT };

static uint32_t key_times[KEY_COUNT]; // in us/1000 (near ms)
static uint32_t timeout = 500;
static bool repeated;

static inline uint32_t get_key_time() {
    return esp_timer_get_time()>>10;
}

static portMUX_TYPE key_mux = portMUX_INITIALIZER_UNLOCKED;
 
static void IRAM_ATTR isr(void* arg)
{
    const int i = (int)(intptr_t)arg;
    const uint32_t stamp = get_key_time();
    
    portENTER_CRITICAL_ISR(&key_mux);
    key_times[i] = stamp;
    portEXIT_CRITICAL_ISR(&key_mux);
}

void keys_setup()
{
    for (int i = 0; i < KEY_COUNT; i++) {
        pinMode(hardware.keys[i], INPUT_PULLUP);
        attachInterruptArg(hardware.keys[i], isr, (void*)(intptr_t)i, FALLING);
    }
}

bool keys_pwr_pressed()
{
    portENTER_CRITICAL(&key_mux);
    const bool ret = key_times[KEY_PWR] != 0;
    key_times[KEY_PWR] = 0;
    portEXIT_CRITICAL(&key_mux);
    return ret;
}

static bool keys[KEY_COUNT];
static void readkeys()
{
    for (int i = 0; i < KEY_COUNT; i++)
        keys[i] = !digitalRead(hardware.keys[i]);
//    printf("read keys %d %d %d %d\n", keys[0], keys[1] ,keys[2], keys[3]);
//    printf("read key times %ld %ld %ld %ld\n", key_times[0], key_times[1] ,key_times[2], key_times[3]);
}

static bool pressed(int key, bool repeat=true)
{
    if(keys[key]) {
        portENTER_CRITICAL(&key_mux);
        const bool do_repeat =
            repeat && key_times[key] &&
            get_key_time() - key_times[key] > timeout;
        
        if (do_repeat)
            key_times[key] += timeout;
        
        portEXIT_CRITICAL(&key_mux);
        
        if (do_repeat) {
            repeated = true;
            timeout = 300;
            return true;
        }
    } else {
        portENTER_CRITICAL(&key_mux);
        if(key_times[key]) {
            key_times[key] = 0;
            portEXIT_CRITICAL(&key_mux);
            if(!repeated)
                return true;
            repeated = false;
            timeout = 500;
        } else
            portEXIT_CRITICAL(&key_mux);
    }
    return false;
}

static bool held(int key)
{
    portENTER_CRITICAL(&key_mux);
    uint32_t key_time = key_times[key];
    portEXIT_CRITICAL(&key_mux);

    if(!repeated && keys[key] && key_time && get_key_time() - key_time > 500) {
        repeated = true;
        return true;
    }
    return false;
}

void keys_poll()
{
    readkeys();

    if(keys[KEY_PAGE_UP] && keys[KEY_PAGE_DOWN])
        wireless_toggle_mode();
    else if (pressed(KEY_PAGE_UP)) {
        //printf("KEY UP\n");
        display_change_page(1);
    } else if (pressed(KEY_PAGE_DOWN)) {
        //printf("KEY DOWN\n");
        display_change_page(-1);
    } else if (pressed(KEY_MENU, false)) {
        //printf("KEY SCALE\n");
        display_menu_scale();
    } else if (held(KEY_MENU)) {
        //printf("KEY MENU\n");
        if(in_menu)
            settings_store();
        buzzer_buzz(in_menu ? 1000 : 600, 50, 0);
        in_menu = !in_menu;
    } else if (pressed(KEY_PWR, false)) {
        bool on = display_toggle();
        menu_reset();
        if(!on) {
            //printf("Settings power button is %s\n", settings.power_button.c_str());
            draw_clear(false);
            if(settings.power_button != "screenoff") {
                settings_store(); // Include navigation changes before sleeping.
                while(!digitalRead(hardware.keys[KEY_PWR])); // wait for button to release
                esp_sleep_enable_ext0_wakeup(static_cast<gpio_num_t>(hardware.keys[KEY_PWR]), LOW);
                // wake up in 60 seconds                
                if(settings.power_button == "powersave")
                    esp_sleep_enable_timer_wakeup(60 * 1000 * 1000);
                printf("going to sleep\n");

                extio_clr(EXTIO_ENA_NMEA | EXTIO_LED);
                extio_hold(EXTIO_ENA_NMEA | EXTIO_LED);

                gpio_deep_sleep_hold_en();
                esp_deep_sleep_start();
            }
        }
    } else if (held(KEY_PWR)) {
        settings_store(); // Linux exits here; the ESP restarts.
        ESP.restart();
    }
}
