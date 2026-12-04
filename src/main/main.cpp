/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@proton.me>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include <stdio.h>
#include <inttypes.h>
#include <string>

#ifdef __linux__
#include "platform.h"
#else
#include <nvs_flash.h>
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_system.h"
#include <esp_ota_ops.h>

#include "driver/i2c.h"
#endif

#include "Arduino.h"

#include "zeroconf.h"
#include "web.h"
#include "settings.h"
#include "display.h"
#include "draw.h"
#include "nmea.h"
#include "ais.h"
#include "signalk.h"
#include "pypilot_client.h"
#include "serial.h"
#include "accel.h"
#include "menu.h"
#include "buzzer.h"
#include "utils.h"
#include "keys.h"
#include "alarm.h"
#include "history.h"
#include "extio.h"
#include "wireless.h"
#if defined(CONFIG_IDF_TARGET_ESP32S3) && !defined(__linux__)
#include "sx1262.h"
#endif

#include "../../sensors/common/dhcp.h"

#define TAG "main"

static uint32_t time_ms() {
    return esp_timer_get_time() / 1000;
}

#ifdef MFD_GRAPHICS_BENCHMARK
void graphics_benchmark_firmware();
#endif

extern "C" void app_main(void)
{    
    ESP_ERROR_CHECK(nvs_flash_init());
    initArduino();
 
    // Arduino-like setup()
    extio_setup();
    extio_set(EXTIO_LED, true);

#ifdef MFD_GRAPHICS_BENCHMARK
    graphics_benchmark_firmware();
    return;
#endif

    printf("pypilot_mfd, %" PRIu32 "\n", time_ms());

    const esp_partition_t *partition = esp_ota_get_running_partition();
    printf("Currently running partition: %s\r\n", partition->label);
    
    /* Print chip information */
    esp_chip_info_t chip_info;
    esp_chip_info(&chip_info);
    printf("This is %s chip with %d CPU core(s), %s%s%s%s, ",
           CONFIG_IDF_TARGET,
           chip_info.cores,
           (chip_info.features & CHIP_FEATURE_WIFI_BGN) ? "WiFi/" : "",
           (chip_info.features & CHIP_FEATURE_BT) ? "BT" : "",
           (chip_info.features & CHIP_FEATURE_BLE) ? "BLE" : "",
           (chip_info.features & CHIP_FEATURE_IEEE802154) ? ", 802.15.4 (Zigbee/Thread)" : "");
    unsigned major_rev = chip_info.revision / 100;
    unsigned minor_rev = chip_info.revision % 100;
    printf("silicon revision v%d.%d, ", major_rev, minor_rev);
    uint32_t flash_size;
    if(esp_flash_get_size(NULL, &flash_size) != ESP_OK) {
        printf("Get flash size failed");
        return;
    }
    printf("%" PRIu32 "MB %s flash\n", flash_size / (uint32_t)(1024 * 1024),
           (chip_info.features & CHIP_FEATURE_EMB_FLASH) ? "embedded" : "external");

    accel_setup();
    printf("accel_setup_done, %" PRIu32 "\n", time_ms());
    
    settings_load();
#ifdef __linux__
    linux_settings_loaded();
#endif
    settings_store();
    printf("settings_load_done, %" PRIu32 "\n", time_ms());
    
    serial_setup();

    wireless_setup();
    printf("wireless_setup_done, %" PRIu32 "\n", time_ms());

    history_setup();
    printf("history_setup_done, %" PRIu32 "\n", time_ms());

    alarm_setup();
    printf("alarm_setup %" PRIu32 "\n", time_ms());

    keys_setup();
    printf("keys_setup_done, %" PRIu32 "\n", time_ms());

    // if we woke up to log data (power save) just do that for 5 seconds
    // then go back to sleep
    if(esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_TIMER &&
       settings.power_button == "powersave") {
        printf("woke into power save loop\n");
        while(!keys_pwr_pressed()) {
            serial_poll();
            wireless_poll(); // receive sensor data
            history_poll();
            alarm_poll();
            vTaskDelay(100 / portTICK_PERIOD_MS);
            
            if(esp_timer_get_time() > 3000000ULL) { // pwr not pressed, go back to sleep
                printf("going back to sleep\n");
                esp_sleep_enable_ext0_wakeup(GPIO_NUM_0, LOW);
                esp_sleep_enable_timer_wakeup(60 * 1000 * 1000);
                esp_deep_sleep_start();
            }
        }
        //while(!digitalRead(0)); // wait for button to release
    }
    
    mdns_setup();
    printf("mdns_setup_done, %" PRIu32 "\n", time_ms());

    web_setup();
    printf("web_setup_done, %" PRIu32 "\n", time_ms());

    //dns_server_config_t config = DNS_SERVER_CONFIG_SINGLE("*" /* all A queries */, "WIFI_AP_DEF" /* softAP netif ID */);
    //start_dns_server(&config);
    dhcp_set_captiveportal_url();
    uint64_t t0 = esp_timer_get_time();
    ESP_LOGI(TAG, "dhcp_set_captiveportal  %lld", t0);
    
    int ss = CONFIG_ARDUINO_LOOP_STACK_SIZE;
    if (ss < 16384)
        printf("WARNING STACK TOO SMALL, %" PRIu32 "\n", time_ms());
    printf("Stack Size %d\n", ss);
    
    accel_read();
    display_setup();
#if defined(CONFIG_IDF_TARGET_ESP32S3) && !defined(__linux__)
    sx1262_setup();
#endif
    printf("display_setup  %" PRIu32 "\n", time_ms());
    
    menu_setup();
#ifdef __linux__
    linux_ui_ready();
#endif
    printf("menu_setup  %" PRIu32 "\n", time_ms());

    printf("Minimum free heap size: %" PRIu32 " bytes\n", esp_get_minimum_free_heap_size());

    extio_set(EXTIO_LED, false);

#ifdef __linux__
    const uint64_t period_us = pypilot_service_mode ? 100000 : 50000;
#else
    const uint64_t period_us = 50000;
#endif
    for(;;) {
#ifdef __linux__
        if (!linux_poll()) break;
#endif
        uint64_t t1 = esp_timer_get_time();
        wireless_poll();
#if defined(CONFIG_IDF_TARGET_ESP32S3) && !defined(__linux__)
        sx1262_poll();
#endif
        extio_poll();
        keys_poll();
        serial_poll();
        nmea_poll();
        ais_poll();

#ifdef __linux__
        signalk_poll(); // ESP transport is still deferred; share decoding and data arbitration.
#endif
        pypilot_client_poll();
        alarm_poll();
        buzzer_poll();
        web_poll();
        settings_color_schemes_refresh();

        display_poll();
#ifdef __linux__
        linux_present();
#endif
        history_poll();

        const uint64_t elapsed = esp_timer_get_time() - t1;
        if (elapsed < period_us)
            vTaskDelay(pdMS_TO_TICKS((period_us - elapsed) / 1000));
    }
}
