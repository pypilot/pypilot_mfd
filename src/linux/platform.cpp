/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#ifdef LINUX_GLUT
#include <GL/freeglut.h>
#include <GL/glx.h>
#endif
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <stdexcept>
#include <thread>
#include <unistd.h>
#include <netdb.h>
#include <arpa/inet.h>
#include <vector>
#include "platform.h"
#include "storage.h"
#include "settings.h"
#include "draw.h"
#include "display.h"
#include "history.h"
#include "ais.h"
#include "menu.h"
#include "zeroconf.h"

linux_options host_options;
bool linux_service_idle = false;
extern uint8_t *framebuffer;

namespace {
const auto started = std::chrono::steady_clock::now();
volatile sig_atomic_t quitting;
int eeprom_fd = -1, log_level = ESP_LOG_WARN;
bool screen_on = true, first_run, app_ready, ui_ready;
bool frame_pending;
#ifdef LINUX_GLUT
int window;
bool texture_dirty = true;
bool window_portrait;
std::vector<uint8_t> presented_frame;
std::array<bool, 512> held_keys{};
#endif
std::vector<uint8_t> pixels;
std::array<int, 64> gpio{};
std::array<void (*)(void *), 64> interrupts{};
std::array<void *, 64> interrupt_args{};
}

extern "C" int64_t esp_timer_get_time()
{
    return std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - started).count();
}

void linux_console_hide();
void linux_console_show();

static void report(const char *prefix, const char *format, va_list args)
{
    linux_console_hide();
    fputs(prefix, stderr);
    vfprintf(stderr, format, args);
    fputs(isatty(STDERR_FILENO) ? "\r\n" : "\n", stderr);
    linux_console_show();
}

void linux_trace(const char *format, ...)
{
    if (!host_options.trace_io) return;
    va_list args;
    va_start(args, format);
    report("[io] ", format, args);
    va_end(args);
}

void esp_log_level_set(const char *, int level) { log_level = level; }
void linux_log(int level, const char *tag, const char *format, ...)
{
    if (level > log_level) return;
    char prefix[128];
    snprintf(prefix, sizeof prefix, "%s: ", tag);
    va_list args;
    va_start(args, format);
    report(prefix, format, args);
    va_end(args);
}

void linux_check_esp(int error, const char *expression)
{
    if (error) throw std::runtime_error(std::string("ESP call failed: ") + expression);
}

bool linux_running() { return !quitting; }
void linux_request_quit() { quitting = 1; }
static void stop_signal(int) { quitting = 1; }

void vTaskDelay(unsigned milliseconds)
{
    if (linux_service_idle) {
        // Web activity wakes the main thread immediately. A one-second timeout
        // also services data expiry and signals delivered to another thread.
        double wait_ms = 1000;
        if (host_options.run_for > 0)
            wait_ms = std::clamp(host_options.run_for * 1000 - esp_timer_get_time() / 1000., 0., wait_ms);
        if (linux_running()) linux_web_wait_for_client(unsigned(std::ceil(wait_ms)));
        return;
    }
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
    do {
#ifdef LINUX_GLUT
        if (window) glutMainLoopEvent();
#endif
        if (!linux_running()) return;
        auto left = until - std::chrono::steady_clock::now();
        if (left <= decltype(left)::zero()) break;
        // Keep the frame cadence, but service console input as soon as it
        // arrives. Dispatch on this thread, after setup and between frames.
        auto wait = left;
#ifdef LINUX_GLUT
        if (window)
            wait = std::min(left, std::chrono::duration_cast<decltype(left)>(std::chrono::milliseconds(10)));
#endif
        if (app_ready)
            linux_console_wait(std::chrono::ceil<std::chrono::milliseconds>(wait).count());
        else
            std::this_thread::sleep_for(wait);
    } while (true);
}

void pinMode(int pin, int mode)
{
    if (pin >= 0 && pin < int(gpio.size()) && mode == INPUT_PULLUP) gpio[pin] = HIGH;
}
int digitalRead(int pin) { return pin >= 0 && pin < int(gpio.size()) ? gpio[pin] : HIGH; }
void digitalWrite(int pin, int value)
{
    if (pin < 0 || pin >= int(gpio.size())) return;
    if (gpio[pin] != value) linux_trace("GPIO%d = %d", pin, value);
    gpio[pin] = value;
}
void attachInterruptArg(int pin, void (*callback)(void *), void *arg, int)
{
    if (pin < 0 || pin >= int(gpio.size())) return;
    interrupts[pin] = callback;
    interrupt_args[pin] = arg;
}
void gpio_hold_en(int pin) { linux_trace("GPIO%d held at %d", pin, digitalRead(pin)); }
void gpio_hold_dis(int pin) { linux_trace("GPIO%d hold released", pin); }
void esp_deep_sleep_start()
{
    linux_trace("power-down requested; closing the Linux client");
    linux_request_quit();
}
void linux_display_power(bool on)
{
    if (screen_on != on) {
        linux_trace("display %s", on ? "on" : "off");
        frame_pending = true;
    }
    screen_on = on;
}

void linux_set_button(int index, bool down)
{
    if (index < 0 || index >= 4) return;
    int pin = hardware.keys[index];
    int previous = gpio[pin];
    gpio[pin] = down ? LOW : HIGH;
    if (previous != gpio[pin] && down && interrupts[pin]) interrupts[pin](interrupt_args[pin]);
}

#ifdef LINUX_GLUT
static void update_buttons()
{
    linux_set_button(0, held_keys['4'] || held_keys[256 + GLUT_KEY_UP]);
    linux_set_button(1, held_keys['3'] || held_keys['\r']);
    linux_set_button(2, held_keys['2'] || held_keys[256 + GLUT_KEY_DOWN]);
    linux_set_button(3, held_keys['1'] || held_keys[' ']);
}
static void key_down(unsigned char key, int, int)
{
    if (key == 27 || key == 'q' || key == 'Q') { linux_request_quit(); return; }
    held_keys[key] = true;
    update_buttons();
}
static void key_up(unsigned char key, int, int)
{
    held_keys[key] = false;
    update_buttons();
}
static void special_down(int key, int, int)
{
    if (key >= 0 && key < 256) held_keys[256 + key] = true;
    update_buttons();
}
static void special_up(int key, int, int)
{
    if (key >= 0 && key < 256) held_keys[256 + key] = false;
    update_buttons();
}
static void entry(int state)
{
    if (state == GLUT_LEFT) { held_keys.fill(false); update_buttons(); }
}
static void close_window() { window = 0; linux_request_quit(); }
#endif

static void convert_frame(const uint8_t *source)
{
    pixels.resize(hardware.width * hardware.height * 3);
    for (int i = 0; i < hardware.width * hardware.height; ++i) {
        unsigned r = 0, g = 0, b = 0;
        if (screen_on && source) {
            if (hardware_is_rgb()) {
                unsigned v = source[i];
                r = (v >> 5) & 7;
                g = (v >> 2) & 7;
                b = v & 3;
                r = (r << 5) | (r << 2) | (r >> 1);
                g = (g << 5) | (g << 2) | (g >> 1);
                b *= 85;
            } else {
                unsigned v = (source[i / 4] >> (2 * (i % 4))) & 3;
                r = g = b = (settings.invert ? 3 - v : v) * 85;
            }
        }
        pixels[3*i] = r; pixels[3*i+1] = g; pixels[3*i+2] = b;
    }
}

#ifdef LINUX_GLUT
static void repaint()
{
    glClear(GL_COLOR_BUFFER_BIT);
    if (screen_on && !presented_frame.empty()) {
        glEnable(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, 0);
        if (texture_dirty) {
            // OpenGL accepts the native packed RGB332 pixels directly.
            // Only mono and PPM screenshots need RGB24 expansion on the CPU.
            if (hardware_is_rgb())
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, hardware.width, hardware.height,
                               GL_RGB, GL_UNSIGNED_BYTE_3_3_2, presented_frame.data());
            else {
                convert_frame(presented_frame.data());
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, hardware.width, hardware.height,
                               GL_RGB, GL_UNSIGNED_BYTE, pixels.data());
            }
            texture_dirty = false;
        }
        glBegin(GL_QUADS);
        if (window_portrait) {
            // Turn the physical panel counterclockwise for both odd rotations:
            // logical rotation 1 is upright and rotation 3 remains inverted.
            glTexCoord2f(0, 0); glVertex2f(0, 0);
            glTexCoord2f(0, 1); glVertex2f(1, 0);
            glTexCoord2f(1, 1); glVertex2f(1, 1);
            glTexCoord2f(1, 0); glVertex2f(0, 1);
        } else {
            glTexCoord2f(0, 1); glVertex2f(0, 0);
            glTexCoord2f(1, 1); glVertex2f(1, 0);
            glTexCoord2f(1, 0); glVertex2f(1, 1);
            glTexCoord2f(0, 0); glVertex2f(0, 1);
        }
        glEnd();
        glDisable(GL_TEXTURE_2D);
    }
    glutSwapBuffers();
}

static void reshape(int width, int height)
{
    const int view_width = window_portrait ? hardware.height : hardware.width;
    const int view_height = window_portrait ? hardware.width : hardware.height;
    const double scale = std::min(double(width) / view_width, double(height) / view_height);
    int w = int(view_width * scale), h = int(view_height * scale);
    glViewport((width - w) / 2, (height - h) / 2, w, h);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, 1, 0, 1, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
}

static bool update_window_orientation()
{
    if (!window || window_portrait == !landscape) return false;
    window_portrait = !landscape;
    const int width = glutGet(GLUT_WINDOW_WIDTH), height = glutGet(GLUT_WINDOW_HEIGHT);
    glutReshapeWindow(height, width);
    return true;
}

static void configure_swap_interval()
{
    // app_main already limits the display to 20 Hz. Waiting for desktop
    // vsync here can stall the entire application (including the console)
    // when the compositor throttles an obscured/background window.
    Display *display = glXGetCurrentDisplay();
    GLXDrawable drawable = glXGetCurrentDrawable();
    GLXContext context = glXGetCurrentContext();
    if (!display || !drawable || !context) return;
    int screen = DefaultScreen(display);
    glXQueryContext(display, context, GLX_SCREEN, &screen);
    const char *available = glXQueryExtensionsString(display, screen);
    if (!available) return;
    const std::string extensions = std::string(" ") + available + " ";
    if (extensions.find(" GLX_EXT_swap_control ") != std::string::npos) {
        auto swap_interval = reinterpret_cast<PFNGLXSWAPINTERVALEXTPROC>(
            glXGetProcAddress(reinterpret_cast<const GLubyte *>("glXSwapIntervalEXT")));
        if (swap_interval) {
            swap_interval(display, drawable, 0);
            return;
        }
    }
    if (extensions.find(" GLX_MESA_swap_control ") != std::string::npos) {
        auto swap_interval = reinterpret_cast<PFNGLXSWAPINTERVALMESAPROC>(
            glXGetProcAddress(reinterpret_cast<const GLubyte *>("glXSwapIntervalMESA")));
        if (swap_interval) swap_interval(0);
    }
}

#endif

static bool storage_read(void *, uint32_t address, uint8_t *buffer, size_t count)
{
    return pread(eeprom_fd, buffer, count, address) == ssize_t(count);
}
static bool storage_write(void *, uint32_t address, const uint8_t *buffer, size_t count)
{
    return pwrite(eeprom_fd, buffer, count, address) == ssize_t(count);
}
static int64_t storage_seconds(void *) { return esp_timer_get_time() / 1000000; }
static bool storage_retained(void *) { return false; }

void linux_initialize(int, char **argv)
{
#ifndef LINUX_GLUT
    if (host_options.render_display && !host_options.headless)
        throw std::runtime_error("Window support was disabled at build time. Use --headless with --rgb or --mono, or rebuild with freeglut and OpenGL.");
#endif
    setvbuf(stdout, nullptr, _IOLBF, 0);
    std::signal(SIGINT, stop_signal);
    std::signal(SIGTERM, stop_signal);
    std::signal(SIGPIPE, SIG_IGN);
    gpio.fill(HIGH);
    hardware = hardware_defaults((host_options.rgb ? 8 : 2) * 1024 * 1024);
    if (host_options.data_dir.empty()) {
        const char *state = std::getenv("XDG_STATE_HOME");
        const char *user_home = std::getenv("HOME");
        host_options.data_dir = linux_shared_data_dir(user_home ? user_home : "", state ? state : "");
    }
    std::filesystem::create_directories(host_options.data_dir);
    std::filesystem::current_path(host_options.data_dir);
    first_run = !std::filesystem::exists("settings.json") && !std::filesystem::exists("settings.json.bak");
    if (first_run) {
        settings.defaults();
        settings.input_usb = !pypilot_service_mode; // stdin is the Linux virtual UART0.
        settings.wifi_mode = "none";
        settings_store();
    }
    fprintf(stderr, "State: %s\n", std::filesystem::current_path().c_str());

    eeprom_fd = open("history.eeprom", O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (eeprom_fd < 0) throw std::runtime_error("Cannot open history.eeprom");
    off_t size = lseek(eeprom_fd, 0, SEEK_END);
    if (size == 0) {
        std::array<uint8_t, 65536> empty;
        empty.fill(0xff);
        if (pwrite(eeprom_fd, empty.data(), empty.size(), 0) != ssize_t(empty.size()))
            throw std::runtime_error("Cannot initialize history.eeprom");
    } else if (size != 65536) throw std::runtime_error("history.eeprom must contain 65536 bytes");
    history_backend backend{nullptr, storage_read, storage_write, storage_seconds, storage_retained};
    if (!history_configure(history_storage_config{}, &backend))
        throw std::runtime_error("Cannot configure history storage");

#ifdef LINUX_GLUT
    if (host_options.render_display && !host_options.headless) {
        int argc = 1;
        char *glut_argv[] = {argv[0], nullptr};
        glutInit(&argc, glut_argv);
        glutSetOption(GLUT_ACTION_ON_WINDOW_CLOSE, GLUT_ACTION_CONTINUE_EXECUTION);
        glutInitDisplayMode(GLUT_DOUBLE | GLUT_RGB);
        double scale = host_options.scale ? host_options.scale : (host_options.rgb ? 1 : 3);
        window_portrait = host_options.rotation == 1 || host_options.rotation == 3;
        glutInitWindowSize(int((window_portrait ? hardware.height : hardware.width) * scale),
                           int((window_portrait ? hardware.width : hardware.height) * scale));
        window = glutCreateWindow(host_options.rgb ? "pypilot_mfd - RGB332" : "pypilot_mfd - JLX256160");
        configure_swap_interval();
        glBindTexture(GL_TEXTURE_2D, 0);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, hardware.width, hardware.height, 0,
                     GL_RGB, GL_UNSIGNED_BYTE, nullptr);
        glutDisplayFunc(repaint);
        glutReshapeFunc(reshape);
        glutKeyboardFunc(key_down);
        glutKeyboardUpFunc(key_up);
        glutSpecialFunc(special_down);
        glutSpecialUpFunc(special_up);
        glutEntryFunc(entry);
        glutCloseFunc(close_window);
        glutIgnoreKeyRepeat(1);
    }
#endif
}

static std::string resolve_ipv4(const std::string &host)
{
    addrinfo hints{}, *result = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    int error = getaddrinfo(host.c_str(), nullptr, &hints, &result);
    if(error) throw std::runtime_error("Cannot resolve " + host + ": " + gai_strerror(error));
    char address[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in *>(result->ai_addr)->sin_addr,
              address, sizeof address);
    freeaddrinfo(result);
    return address;
}

void linux_settings_loaded()
{
    if (host_options.rotation >= 0) settings.rotation = host_options.rotation;
    if (settings.rotation < 0 || settings.rotation > 4) settings.rotation = 0;
    if (pypilot_service_mode && host_options.pypilot_host.empty()) settings.pypilot_addr = "127.0.0.1";
    // Explicit hostnames are resolved once during startup, before the UI loop.
    if (host_options.network && !host_options.pypilot_host.empty()) {
        if (host_options.pypilot_host != "auto")
            settings.pypilot_addr = resolve_ipv4(host_options.pypilot_host);
        if (!pypilot_service_mode) {
            settings.input_nmea_pypilot = true;
            settings.input_pypilot = true;
        }
    }
    if (host_options.network && !host_options.signalk_host.empty()) {
        if (host_options.signalk_host != "auto") {
            settings.signalk_addr = resolve_ipv4(host_options.signalk_host);
            settings.signalk_port = host_options.signalk_port;
        }
        settings.input_signalk = true;
    }
    if (host_options.network && !host_options.nmea_host.empty()) {
        settings.nmea_tcp_client_addr = resolve_ipv4(host_options.nmea_host);
        settings.nmea_tcp_client_port = host_options.nmea_port;
        settings.input_nmea_tcp_client = true;
    }
    settings_apply_service_mode();
}

bool linux_pypilot_host_is_fixed()
{
    return host_options.pypilot_host != "auto" &&
        (pypilot_service_mode || !host_options.pypilot_host.empty());
}
void linux_ui_ready()
{
    app_ready = true;
    if (!host_options.render_display) return;
    ui_ready = true;
#ifdef LINUX_GLUT
    update_window_orientation(); // Saved rotation is known after app_main loads settings.
#endif
    in_menu = host_options.start_menu;
    if (!host_options.dashboard_page.empty() && !display_select_dashboard(host_options.dashboard_page))
        throw std::runtime_error("Unknown or disabled dashboard page: " + host_options.dashboard_page);
    // Initialize the menu's lazy selection before keyboard events can arrive.
    draw_clear(true);
    draw_color(TEXT_COLOR);
    menu_render();
    frame_pending = true;
}

static void demo_ais(double seconds, uint64_t now, float latitude, float longitude)
{
    // Local display targets, like the other demo readings. Closed tracks keep
    // two boats on the 0.5 nmi plot and spread the others over the larger ranges.
    static const struct {
        const char *name, *type;
        double radius, excursion, speed, phase, turn;
    } targets[] = {
        {"DEMO 1", "Pleasure Craft", .18, .04, 5, .3, 1},
        {"DEMO 2", "Sailing",        .36, .06, 7, 2.2, -1},
        {"DEMO 3", "Passenger",     1.40, .45, 12, 4.0, 1},
        {"DEMO 4", "Cargo",         5.50, 1.50, 18, 5.4, -1}
    };
    const double radians = std::acos(-1.0) / 180;
    const double simulated_seconds = seconds; // Demo tracks now advance in real time.
    for (size_t i = 0; i < std::size(targets); ++i) {
        const auto &target = targets[i];
        const int mmsi = 990000001 + i;
        auto [it, inserted] = ships.try_emplace(mmsi);
        ship &s = it->second;
        if (inserted) {
            s.mmsi = mmsi;
            s.name = target.name;
            s.shiptype = target.type;
            s.status = i == 1 ? "Under way sailing" : "Under way using engine";
            s.rot = NAN;
        }
        const double rate = target.turn * target.speed / (3600 * target.radius);
        const double angle = target.phase + rate * simulated_seconds;
        const double radius = target.radius + target.excursion * std::sin(2 * angle);
        const double dr = 2 * target.excursion * std::cos(2 * angle);
        const double x = radius * std::cos(angle), y = radius * std::sin(angle);
        // Course and speed follow the track's tangent in simulated time.
        const double vx = (dr * std::cos(angle) - radius * std::sin(angle)) * rate;
        const double vy = (dr * std::sin(angle) + radius * std::cos(angle)) * rate;
        s.lat = latitude + y / 60;
        s.lon = longitude + x / (60 * std::cos(latitude * radians));
        s.sog = std::hypot(vx, vy) * 3600;
        s.cog = std::fmod(std::atan2(vx, vy) / radians + 360, 360);
        s.hdg = s.cog;
        s.position_updated(now);
    }
    display_data_update(AIS_DATA, 0, USB_NMEA_DATA);
}

static void demo_data()
{
    static int64_t last = -1000000;
    int64_t now = esp_timer_get_time();
    if (now - last < 200000) return;
    last = now;
    double t = now / 1000000.0;
    display_data_update(WIND_SPEED, 12 + 3 * std::sin(t / 5), USB_NMEA_DATA);
    display_data_update(WIND_ANGLE, 5 + 15 * std::sin(t / 8) + 40*std::cos(t/45), USB_NMEA_DATA);
    display_data_update(GPS_SPEED, 5.5 + .5 * std::sin(t / 9), USB_NMEA_DATA);
    display_data_update(GPS_HEADING, 125 + 50 * std::sin(t / 12), USB_NMEA_DATA);
    // Keep bow heading distinct from GPS course to exercise the compass rose
    // and COG marker. These are synthetic true headings, not a WMM correction.
    display_data_update(TRUE_HEADING, 117 + 50 * std::sin(t / 12) + 3 * std::sin(t / 7), USB_NMEA_DATA);
    display_data_update(BAROMETRIC_PRESSURE, (1013 + std::sin(t / 30)) / 1000, USB_NMEA_DATA);
    display_data_update(AIR_TEMPERATURE, 22, USB_NMEA_DATA);
    display_data_update(RELATIVE_HUMIDITY, 65, USB_NMEA_DATA);
    display_data_update(AIR_QUALITY, 1.0, USB_NMEA_DATA);
    display_data_update(BATTERY_VOLTAGE, 12.7, USB_NMEA_DATA);
    display_data_update(WATER_SPEED, 5.2, USB_NMEA_DATA);
    display_data_update(LEEWAY_ANGLE, 4 * std::sin(t / 19), USB_NMEA_DATA);
    display_data_update(WATER_TEMPERATURE, 18, USB_NMEA_DATA);
    display_data_update(DEPTH, 12 + 2 * std::sin(t / 15), USB_NMEA_DATA);
    display_data_update(COMPASS_HEADING, 125+120*std::sin(t / 30), USB_NMEA_DATA);
    display_data_update(LATITUDE, 37.8, USB_NMEA_DATA);
    display_data_update(LONGITUDE, -122.4, USB_NMEA_DATA);
    display_data_update(PITCH, 5*std::sin(t / 60), USB_NMEA_DATA);
    display_data_update(HEEL, 5+3*std::cos(t / 6), USB_NMEA_DATA);
    display_data_update(RATE_OF_TURN, std::sin(t/20)+3*std::cos(t / 6), USB_NMEA_DATA);
    display_data_update(RUDDER_ANGLE, 10*std::cos(t / 40), USB_NMEA_DATA);
    display_data_update(TIME, t, USB_NMEA_DATA);
    float latitude, longitude;
    if (display_data_get(LATITUDE, latitude) && display_data_get(LONGITUDE, longitude))
        demo_ais(t, now, latitude, longitude);
}

bool linux_poll()
{
#ifdef LINUX_GLUT
    if (window) glutMainLoopEvent();
#endif
    if (host_options.run_for > 0 && esp_timer_get_time() >= host_options.run_for * 1000000)
        linux_request_quit();
    if (pypilot_service_mode && !host_options.demo) {
        const bool monitoring = settings.anchor_alarm_distance || settings.course_alarm_error ||
            settings.gps_speed_alarm || settings.wind_speed_alarm || settings.water_speed_alarm ||
            settings.weather_alarm_min_pressure || settings.weather_alarm_pressure_rate_value ||
            settings.weather_alarm_lightning_distance || settings.depth_alarm_min ||
            settings.depth_alarm_rate_value || settings.ais_alarm || settings.pypilot_alarm_noconnection ||
            settings.pypilot_alarm_fault || settings.pypilot_alarm_no_imu ||
            settings.pypilot_alarm_no_motor_controller || settings.pypilot_alarm_lost_mode;
        linux_service_idle = !monitoring && linux_web_idle();
    }
    if (linux_running() && host_options.demo) demo_data();
    return linux_running();
}

void linux_present()
{
#ifdef LINUX_GLUT
    if (!window || !frame_pending) return;
    frame_pending = false;
    static bool previous_power, previous_invert;
    bool changed = update_window_orientation();
    changed = changed || screen_on != previous_power ||
                   (!hardware_is_rgb() && settings.invert != previous_invert);
    previous_power = screen_on;
    previous_invert = settings.invert;
    if (screen_on && framebuffer) {
        size_t size = hardware.width * hardware.height / (hardware_is_rgb() ? 1 : 4);
        if (presented_frame.size() != size || std::memcmp(presented_frame.data(), framebuffer, size)) {
            presented_frame.assign(framebuffer, framebuffer + size);
            changed = true;
        }
    }
    // Render at the firmware cadence, but do not upload/swap identical frames.
    if (!changed) return;
    texture_dirty = true;
    glutPostRedisplay();
#endif
}

void linux_frame_complete()
{
    frame_pending = true;
    static int rendered;
    if (host_options.frames && ++rendered >= host_options.frames)
        linux_request_quit();
}

void linux_write_screenshot(const std::string &path)
{
    if (!ui_ready) throw std::runtime_error("No rendered frame to capture");
    convert_frame(framebuffer);
    FILE *file = fopen(path.c_str(), "wb");
    if (!file) throw std::runtime_error("Cannot open screenshot: " + path);
    fprintf(file, "P6\n%d %d\n255\n", hardware.width, hardware.height);
    bool ok = fwrite(pixels.data(), 1, pixels.size(), file) == pixels.size();
    if (fclose(file)) ok = false;
    if (!ok) throw std::runtime_error("Cannot write screenshot: " + path);
}

void linux_shutdown()
{
    linux_web_shutdown();
    linux_signalk_shutdown();
    mdns_shutdown();
    linux_console_shutdown();
    linux_audio_shutdown();
#ifdef LINUX_GLUT
    if (window) {
        int id = window;
        window = 0;
        glutDestroyWindow(id);
    }
#endif
    if (eeprom_fd >= 0) { close(eeprom_fd); eeprom_fd = -1; }
}

void linux_trace_data(int item, float value, const char *source)
{
    if(host_options.trace_data)
        fprintf(stderr, "DATA %lld %d %s %.9g\n", (long long)esp_timer_get_time(), item, source, double(value));
}
