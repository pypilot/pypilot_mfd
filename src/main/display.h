/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#pragma once
#include "settings.h"
#include "draw.h"
#include <string>
#include <list>
#include <vector>
#include <memory>
#include <cmath>

enum display_item_e { WIND_SPEED,
                      WIND_ANGLE,
                      TRUE_WIND_SPEED,
                      TRUE_WIND_ANGLE,
                      GPS_SPEED,
                      GPS_HEADING,
                      LATITUDE,
                      LONGITUDE,
                      BAROMETRIC_PRESSURE,
                      AIR_TEMPERATURE,
                      RELATIVE_HUMIDITY,
                      AIR_QUALITY,
                      BATTERY_VOLTAGE,
                      WATER_SPEED,
                      WATER_TEMPERATURE,
                      DEPTH,
                      COMPASS_HEADING,
                      PITCH,
                      HEEL,
                      RATE_OF_TURN,
                      RUDDER_ANGLE,
                      TIME,
                      ROUTE_INFO,
                      AIS_DATA,
                      PYPILOT,
                      LEEWAY_ANGLE, // Append to preserve existing measurement IDs.
                      TRUE_HEADING,
                      DISPLAY_COUNT };

void display_setup();
bool display_toggle(bool on=false);
void display_set_mirror_rotation(int);
void display_change_page(int dir);
void display_enter_exit_menu();
void display_menu_scale();
void display_poll();
bool display_data_accepts(display_item_e item, data_source_e source);
void display_data_update(display_item_e item, float value, data_source_e);
bool display_data_get(display_item_e item, float &value);
bool display_data_get(display_item_e item, float &value, std::string &source, uint64_t &time);
void display_auto();
void display_items(std::list<display_item_e> &items);

std::string display_get_item_label(display_item_e item);

struct page_info {
    page_info(const std::string &n, const std::string &d, const std::string &id = "", const std::string &l = "")
        : name(n), description(d), dashboard_id(id), letter(l), enabled(false) {}
    std::string name; // Legacy numeric enabled_pages key; stable letters are shown to users.
    std::string description, dashboard_id;
    std::string letter;
    bool enabled;
};

struct route_info_t {
    std::string from_wpt, to_wpt;
    float target_bearing = NAN;
    float wpt_lat = NAN, wpt_lon = NAN;
    float xte = NAN, brg = NAN;
};

struct display {
    display()
        : x(0), y(0), w(0), h(0), expanding(true) {}
    display(int _x, int _y, int _w, int _h)
        : x(_x), y(_y), w(_w), h(_h), expanding(true) {}
    virtual ~display() = default;
    virtual void render() = 0;
    // Size discovery, allocation of spare space, then drawing preparation.
    virtual void expand() {}
    virtual void redistribute() {}
    virtual void fit() {}
    // Discard fitted geometry before laying out a reusable menu tree again.
    virtual void reset_layout() { x = y = w = h = 0; }
    virtual void getAllItems(std::list<display_item_e> &items) {}
    virtual void cycle_range() {}

    int x, y, w, h;
    bool expanding;
};

struct grid_display : public display {
    grid_display(grid_display *parent=0, int _cols = 1, int _rows = -1)
         : cols(_cols), rows(_rows) { if(parent) parent->add(this); }
    void expand() override;
    void redistribute() override;
    void fit() override;
    void reset_layout() override {
        display::reset_layout();
        for (auto *item : items) item->reset_layout();
    }
    void render();
    void add(display *item);
    void getAllItems(std::list<display_item_e> &items_);
    void cycle_range() override;

    int cols, rows;
    std::list<display*> items;
};

struct page : public grid_display {
    page(std::string _description);
    virtual ~page() {}
    void fit();

    std::string description;
};

// Construct the same widgets used by the built-in pages. A negative range
// follows the LCD's range selector; dashboard widgets can choose their own.
std::unique_ptr<display> display_make_widget(const std::string &type, display_item_e item,
                                           const std::string &label = "", int range = -1,
                                           bool vertical = false, const std::string &field = "",
                                           color_e text_color = TEXT_COLOR);

extern route_info_t route_info;

std::vector<page_info> display_get_pages();
bool display_select_dashboard(const std::string &id, bool enable = false);
bool display_disable_dashboard(const std::string &id);
// Called on the main/display task after console edits, including command bursts.
void display_refresh_dashboard_pages();
std::string display_dashboard_geometry();
extern bool landscape;
extern int page_width, page_height;

#ifdef __linux__
std::string display_builtin_layouts();
// Deterministic host comparison: normal page/status rendering, no frame timer.
// Masking the status strip removes the intentionally different page identifier.
void display_render_page_for_test(size_t index, bool mask_status = true);
display *display_render_widget_for_test(size_t index, const std::vector<size_t> &path);
#endif
