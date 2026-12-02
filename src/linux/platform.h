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
#include <string>
#include "esp_timer.h"
#include "esp_log.h"

struct linenoiseCompletions;
using completion_callback = void (*)(const char *, linenoiseCompletions *);

struct linux_options {
    bool rgb = true;
    bool render_display = false;
    bool sound = true;
    bool trace_io = false;
    bool trace_data = false;
    bool demo = false;
    bool headless = false;
    bool square_layout = false;
    bool start_menu = false;
    bool network = true;
    bool mdns = true;
    bool web = true;
    std::string web_bind = "0.0.0.0";
    int web_port = 9000;
    double scale = 0;
    double run_for = 0;
    int frames = 0;
    int rotation = -1;
    std::string data_dir;
    std::string screenshot;
    std::string dashboard_page;
    std::string dashboard_dump;
    std::string native_export;
    std::string pypilot_host;
    std::string signalk_host;
    int signalk_port = 3000;
    std::string nmea_host;
    int nmea_port = 10110;
};
extern linux_options host_options;
extern bool linux_service_idle;

void linux_initialize(int argc, char **argv);
void linux_shutdown();
void linux_signalk_shutdown();
void linux_web_shutdown();
bool linux_web_idle();
void linux_web_wait_for_client(unsigned milliseconds);
void linux_request_quit();
bool linux_running();
bool linux_poll();
void linux_present();
void linux_frame_complete();
void linux_settings_loaded();
bool linux_pypilot_host_is_fixed();
void linux_ui_ready();
void linux_display_power(bool on);
void linux_set_button(int index, bool down);
void linux_write_screenshot(const std::string &path);
void linux_trace(const char *format, ...);
void linux_trace_data(int item, float value, const char *source);

void linux_console_setup(completion_callback);
void linux_console_poll();
void linux_console_wait(int milliseconds);
void linux_console_shutdown();
void linux_console_write(const char *);
void linux_console_hide();
void linux_console_show();

void linux_audio_setup();
void linux_audio_shutdown();

// Only the small subset of Arduino/ESP used by the shared application.
using gpio_num_t = int;
constexpr int LOW = 0, HIGH = 1, INPUT_PULLUP = 2, OUTPUT = 3, FALLING = 4;
constexpr int GPIO_NUM_0 = 0;
void pinMode(int pin, int mode);
int digitalRead(int pin);
void digitalWrite(int pin, int value);
void attachInterruptArg(int pin, void (*callback)(void *), void *argument, int mode);
void gpio_hold_en(gpio_num_t pin);
void gpio_hold_dis(gpio_num_t pin);
inline void gpio_deep_sleep_hold_en() {}
inline void initArduino() {}
void vTaskDelay(unsigned milliseconds);
#define portTICK_PERIOD_MS 1
#define pdMS_TO_TICKS(ms) (ms)
#define IRAM_ATTR
using portMUX_TYPE = int;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(mux) ((void)(mux))
#define portEXIT_CRITICAL(mux) ((void)(mux))
#define portENTER_CRITICAL_ISR(mux) ((void)(mux))
#define portEXIT_CRITICAL_ISR(mux) ((void)(mux))

struct linux_esp {
    void restart() { linux_request_quit(); }
};
inline linux_esp ESP;
constexpr int ESP_SLEEP_WAKEUP_TIMER = 1;
inline int esp_sleep_get_wakeup_cause() { return 0; }
inline void esp_sleep_enable_ext0_wakeup(gpio_num_t, int) {}
inline void esp_sleep_enable_timer_wakeup(uint64_t) {}
void esp_deep_sleep_start();

using esp_err_t = int;
constexpr int ESP_OK = 0;
void linux_check_esp(int error, const char *expression);
#define ESP_ERROR_CHECK(expr) linux_check_esp((expr), #expr)
inline int nvs_flash_init() { return ESP_OK; }
struct esp_partition_t { const char *label; };
inline const esp_partition_t *esp_ota_get_running_partition() {
    static const esp_partition_t partition = {"linux"};
    return &partition;
}
constexpr int CHIP_FEATURE_WIFI_BGN = 1, CHIP_FEATURE_BT = 2, CHIP_FEATURE_BLE = 4;
constexpr int CHIP_FEATURE_IEEE802154 = 8, CHIP_FEATURE_EMB_FLASH = 16;
struct esp_chip_info_t { unsigned cores, features, revision; };
inline void esp_chip_info(esp_chip_info_t *info) { *info = {2, CHIP_FEATURE_WIFI_BGN | CHIP_FEATURE_BLE, 0}; }
inline int esp_flash_get_size(void *, uint32_t *size) { *size = 8 * 1024 * 1024; return ESP_OK; }
inline uint32_t esp_get_minimum_free_heap_size() { return 0; }
#define CONFIG_IDF_TARGET "esp32s3 (Linux)"
#define CONFIG_ARDUINO_LOOP_STACK_SIZE 16384
