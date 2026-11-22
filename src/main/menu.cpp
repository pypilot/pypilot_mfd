/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include <math.h>

#include <map>
#include <string>
#include <functional>
#include <utility>

#include "alarm.h"
#include "draw.h"
#include "settings.h"
#include "display.h"
#include "utils.h"
#include "menu.h"
#include "buzzer.h"

bool in_menu;
using menu_hook = std::function<void()>;

static bool selectFont(int &wt, int &ht, std::string str) {
    // based on width and height determine best font
    //if(ht > 40) ht = 40;

    int height = ht;
    for(;;) {
        if(!draw_set_font(ht, str))
            break;
        
        int width = draw_text_width(str);
        if(width < wt && ht < height) {
            wt = width;
            return true;
        }
        ht--;
    }
    return false;
}

struct menu_label : public display {
    menu_label(std::string _str, int divisor=0) : height_divisor(divisor), label(_str) {
        expanding = false;
        reset_layout();
    }

    void reset_layout() override {
        display::reset_layout();
        if (height_divisor) h = page_height / height_divisor;
    }

    void render() {
        ht = h;  // it will never get bigger
        int wt = w;
        if(!selectFont(wt, ht, label))
            return;

        // center text
        int yp = y + h/2 - ht/2;
        int xp = x + w/2 - wt/2;
        draw_text(xp, yp, label);
    }

    int ht, height_divisor;
    std::string label;
};

struct menu_item : public menu_label
{
    menu_item(std::string n) : menu_label(n) {}
    virtual void select() = 0;
};

struct menu_page : public page
{
    menu_page(std::string n) : page(n) {}
    virtual void select() = 0;
    virtual void arrows(int dir) = 0;
    virtual void reset() {}
    virtual bool editing_alarm() const { return false; }
    void fit() override {
        reset_layout();
        w = page_width; h = page_height;
        page::fit();
    }
    void render() override {
        if (w != page_width || h != page_height) fit();
        page::render();
    }
};
static menu_page *curmenu = 0;

struct menu_item_menu : public menu_item
{
    menu_item_menu(std::string _name, menu_page *_menu)
        : menu_item(_name), item_menu(_menu) {}

    void select() { curmenu->reset(); curmenu = item_menu; }
    menu_page *item_menu;
};

struct menu : public menu_page
{
    menu(std::string n) : menu_page(n) {
        parent = 0;
        position = 0;
        cols = 1; // 1 column for menu
        have_back = false;
        add(new menu_label(n, 4));
        menu_items = new grid_display(this, 1);
    }

    // put stuff in the menu between the label and the list of menu items
    void insert(display *item)
    {
        auto it = items.end(); // Points to one past the last element
        --it; // Now points to the last element
        items.insert(it, item);
    }

    void add_item(menu_item *item) {
        // expand() resolves rows=-1 into a count. Menu lists can change after
        // that first fit (including the lazy Back item), so invalidate it.
        menu_items->rows = -1;
        menu_items->add(item);
    }

    void add_menu(menu *m) {
        add_item(new menu_item_menu(m->description, m));
        m->parent = this;
    }

    void render() {
        if(!have_back) {
            add_item(new menu_item_menu("Back", parent));
            have_back = true;
            fit();
        }
        draw_color(TEXT_COLOR);
        menu_page::render();
        std::list<display*>::iterator it = menu_items->items.begin();
        std::advance(it, position);
        display *selected = *it;
        if(hardware_is_rgb()) {
            draw_color(TEXT_COLOR);
            draw_box(selected->x,selected->y,selected->w,selected->h);
            draw_color(MENU_SELECTION_TEXT_COLOR);selected->render();
            draw_color(TEXT_COLOR);
        } else draw_box(selected->x,selected->y,selected->w,selected->h,true);
    }

    void select() {
        if(position < menu_items->items.size()) {
            std::list<display*>::iterator it = menu_items->items.begin();
            std::advance(it, position);
            menu_item *i = (menu_item*)*it;
            i->select();
        } else
            printf("invalid menu position!?\n");
    }

    void arrows(int dir) {
#ifndef __linux__
        // Landscape reverses the board buttons, not the Linux keyboard.
        if(landscape)
            dir = -dir;
#endif
        buzzer_buzz(800, 50, 0);
        int count = menu_items->items.size();
        int pos = position - dir;
        if(pos < 0)
            pos = count - 1;
        else if(pos >= count)
            pos = 0;
        position = pos;
    }

    void reset() { position = 0; }

    bool have_back;
    uint8_t position;
    menu *parent;
    grid_display *menu_items;
};

struct menu_item_setting : public menu_item
{
    menu_item_setting(std::string n) : menu_item(n) { }
    void render() {
        // try to fit text along side label
        int wt = w - h, ht = h;
        if(!selectFont(wt, ht, label.c_str()))
            return;

        // center text
        int yp = y + h/2 - ht/2;
        int xp = x + h + (w-h)/2 - wt/2;
        draw_text(xp, yp, label.c_str());

        if(isset())
            draw_circle(x+h/2+2, y+h/2, h/3-2, h/3);
    }

    virtual bool isset() = 0;
};

struct menu_item_bool : public menu_item_setting
{
    menu_item_bool(std::string n, bool &s) : menu_item_setting(n), setting(s) { }
    bool &setting;
    bool isset() { return setting; }
    void select() { setting = !setting; }
};

struct setting_int : public menu_page
{
    setting_int(menu_page *_back, std::string n, int &s, int _min, int _max, int _step, bool _onoff, menu_hook _hook) :
        menu_page(n), back(_back), setting(s), min(_min), max(_max), step(_step), onoff(_onoff), hook(std::move(_hook)) {
        cols = 1; // 1 column for menu
        add(new menu_label(n, 4));
        label = new menu_label(n, 4);
        add(label);
        fit();
    }

    std::string str() {
        if(onoff && setting < min)
            return "off";
        else
            return int_to_str(setting);
    }
    
    void render() {
        label->label = str();
        draw_color(TEXT_COLOR);
        menu_page::render();
    }

    void arrows(int dir) {
        if(dir > 0) {
            setting = onoff && setting < min ? min : setting + step;
            if(setting > max) {
                setting = max;
                buzzer_buzz(1800, 50, 0);
                return;
            }
        } else if(dir < 0) {
            setting -= step;
            if(setting < min) {
                if(onoff) {
                    if(setting) {
                        setting = 0;
                        return;
                    }
                } else
                    setting = min;

                buzzer_buzz(1800, 50, 0);
                return;
            }
        }
        buzzer_buzz(800, 50, 0);
    }

    void select() { curmenu = back; if (hook) hook(); }
    bool editing_alarm() const override { return back && back->editing_alarm(); }

    menu_page *back;
    int &setting;
    int min, max, step;
    bool onoff;
    menu_label *label;
    menu_hook hook;
};

struct menu_item_int : public menu_item
{
    menu_item_int(menu_page *back, std::string n, int &s, int _min, int _max, int _step, bool _onoff = false, menu_hook _hook = {}) :
        menu_item(n),
        setting(back, n, s, _min, _max, _step, _onoff, std::move(_hook)) {}

    void render() {
        std::string s = setting.str();
        std::string l = s + " " + label;

        int wt = w - h, ht = h;
        if(!selectFont(wt, ht, l.c_str()))
            return;

        // align text
        int yp = y + h/2 - ht/2;
        int wl = draw_text_width(label);
        int wv = draw_text_width(s);

        int wf = w - wl - wv;
        
        draw_text(x + wf/4, yp, label);
        draw_text(x+w-wv - wf/4, yp, s);
    }

    void select() { curmenu = &setting; }
    setting_int setting;
};
    
static std::map <alarm_e, menu*> alarm_menus;

struct alarm_display : public grid_display
{
    alarm_display(alarm_e alarm_) : alarm(alarm_),
    current_label("Current:"), last_label("Last alarm:"), reason_label("Reason:"),
    current(" N/A "), last(" never ever "), reason("  ") {
        cols=2;
        if(alarm != PYPILOT_ALARM) {
            add(&current_label);
            add(&current);
        }
        add(&last_label);
        add(&last);
        add(&reason_label);
        add(&reason);
    }

    void render() {
        float c;
        display_item_e item = DISPLAY_COUNT;
        switch(alarm) {
        case ANCHOR_ALARM: c = alarm_anchor_dist;   break;
        case COURSE_ALARM: c = alarm_course_error;  break;
        case GPS_SPEED_ALARM: item = GPS_SPEED;     break;
        case WIND_SPEED_ALARM: item = WIND_SPEED;   break;
        case WATER_SPEED_ALARM: item = WATER_SPEED; break;
        case WEATHER_ALARM: item = BAROMETRIC_PRESSURE; break;
        case DEPTH_ALARM: item = DEPTH;             break;
        case AIS_ALARM:   c = alarm_ship_tcpa;      break;
        case PYPILOT_ALARM:    c = NAN;             break;
        default: c=NAN; break;
        }

        if(item != DISPLAY_COUNT && !display_data_get(item, c))
            c = NAN;

        if(isnan(c))
            current.label = " N/A ";
        else
            current.label = float_to_str(c, 2);

        std::string s_reason;
        uint32_t dt = alarm_last(alarm, s_reason);
        if(!dt) {
            last.label = "never";
            reason.label = "";
        } else {
            last.label = millis_to_str(dt);
            reason.label = s_reason;
        }

        grid_display::render();
    }

    alarm_e alarm;
    menu_label current_label, last_label, reason_label;
    menu_label current, last, reason;
};

struct alarm_menu : public menu
{
    alarm_menu(enum alarm_e _alarm) : menu(alarm_name(_alarm)), alarm(_alarm)
    {
        grid = new grid_display(NULL, landscape ? 2 : 1);
        grid->add(new alarm_display(alarm));
        
        insert(grid);
        alarm_menus[_alarm] = this;
    }
    bool editing_alarm() const override { return true; }
    grid_display *grid;
    alarm_e alarm;
};

void menu_switch_alarm(enum alarm_e alarm)
{
    // Keep the user's alarm editor and unconfirmed values intact. The caller
    // still records the alarm, sounds the buzzer and wakes the display.
    if (in_menu && curmenu && curmenu->editing_alarm()) return;
    auto it = alarm_menus.find(alarm);
    if (it == alarm_menus.end() || !it->second) return;
    curmenu = it->second;
    curmenu->reset(); // reset menu position
    in_menu = true;
}
            
struct anchor_alarm_display : public display
{
    void render() {
        if(settings.anchor_alarm_distance == 0) // turned off
            return;

        draw_color(TEXT_COLOR);
        int thickness = w/120;
        int r;
        if(h < w)
            r = h;
        else
            r = w;
        r -= thickness;
        draw_circle(x+w/2, y+h/2, r/2, thickness);

        // now draw the boat in the circle
        float lat, lon;
        if(!display_data_get(LATITUDE, lat) || !display_data_get(LONGITUDE, lon)) {
            printf("Failed to get lat/lon when anchor alarm set");
            draw_color(TEXT_COLOR);
            return;
        }

        float slat = settings.anchor_lat, slon = settings.anchor_lon;
        float x = cosf(deg2rad(lat))*resolv(lon-slon) * 60;
        float y = (lat-slat)*60;

        // x and y are in miles, normalize to anchor range
        x *= settings.anchor_alarm_distance / 1852;
        y *= settings.anchor_alarm_distance / 1852;

        x *= r, y *= r; // convert to pixels;
        draw_circle(x, y, thickness, thickness);
        draw_color(TEXT_COLOR);
    }
};

struct menu_item_anchor_alarm : public menu_item_int
{
    menu_item_anchor_alarm(menu_page *back)
        : menu_item_int(back, "Range", anchor_alarm_distance, 10, 100, 10, true,
                        [this] { commit_range(); }),
          anchor_alarm_distance(settings.anchor_alarm_distance) {}

    void render() override {
        anchor_alarm_distance = settings.anchor_alarm_distance;
        menu_item_int::render();
    }

    void select() override {
        anchor_alarm_distance = settings.anchor_alarm_distance;
        menu_item_int::select();
    }

    void commit_range() {
        settings.anchor_alarm_distance = anchor_alarm_distance;
        alarm_anchor_reset();
    }

    int anchor_alarm_distance;
};

struct anchor_alarm_menu : public alarm_menu
{
    anchor_alarm_menu() : alarm_menu(ANCHOR_ALARM) {
        grid->add(new anchor_alarm_display);
        add_item(new menu_item_anchor_alarm(this));
    }
};

struct course_alarm_display : public display
{
    void ray(float angle, int thickness) {
        // Inset both ends so the triangles forming the stroke stay in the
        // widget. A direction vector avoids tan()'s singularity at 90 degrees.
        const int pad = thickness / 2 + 2;
        if (w <= 2*pad || h <= 2*pad) return;
        const int ox = x + w/2, oy = y + h - 1 - pad - h/12;
        const float dx = sinf(deg2rad(angle)), dy = -cosf(deg2rad(angle));
        float length = w + h;
        if (dx > 0) length = std::min(length, (x+w-1-pad-ox)/dx);
        if (dx < 0) length = std::min(length, (x+pad-ox)/dx);
        if (dy > 0) length = std::min(length, (y+h-1-pad-oy)/dy);
        if (dy < 0) length = std::min(length, (y+pad-oy)/dy);
        draw_thick_line(ox, oy, ox + int(dx*length), oy + int(dy*length), thickness);
    }

    void render() {
        if(settings.course_alarm_error == 0) // turned off
            return;

        draw_color(TEXT_COLOR);
        int th = std::max(2, w/50);
        float course_alarm = settings.course_alarm_course;
        ray(-settings.course_alarm_error, th);
        ray(settings.course_alarm_error, th);

        float course = NAN;
        if(display_data_get(GPS_HEADING, course)) {
            ray(resolv(course - course_alarm), th);
        }
        // render course and course alarm text
        draw_color(TEXT_COLOR);
        std::string cs = std::isfinite(course) ? float_to_str(course, 1) : "---";
        int wt = w, ht = h/5;
        if (selectFont(wt, ht, cs)) draw_text(x, y, cs);
    }
};

struct menu_item_course_alarm : public menu_item_int
{
    menu_item_course_alarm(menu_page *back)
        : menu_item_int(back, "Course Error", course_alarm_error, 5, 90, 1, true,
                        [this] { course_alarm_reset(); }),
          course_alarm_error(settings.course_alarm_error) {}

    void render() override {
        course_alarm_error = settings.course_alarm_error;
        menu_item_int::render();
    }

    void select() override {
        course_alarm_error = settings.course_alarm_error;
        menu_item_int::select();
    }

    void course_alarm_reset() {
        settings.course_alarm_error = course_alarm_error;
        float course;
        if(display_data_get(GPS_HEADING, course)) {
            settings.course_alarm_course = course;
        } else
            settings.course_alarm_error = 0; // turn off if we dont have gps
    }

    int course_alarm_error;
};
    
struct course_alarm_menu : public alarm_menu
{
    course_alarm_menu() : alarm_menu(COURSE_ALARM) {
        grid->add(new course_alarm_display);
        add_item(new menu_item_course_alarm(this));
    }
};

struct speed_alarm_menu : public alarm_menu
{
    speed_alarm_menu(alarm_e alarm, bool &speed_alarm, int &min_speed, int &max_speed) : alarm_menu(alarm) {
        add_item(new menu_item_bool("Enable", speed_alarm));
        add_item(new menu_item_int(this, "Min Speed", min_speed, 0, 10, 1));
        add_item(new menu_item_int(this, "Max Speed", max_speed, 1, 100, 1));
    }
};

struct weather_alarm_menu : public alarm_menu
{
    weather_alarm_menu() : alarm_menu(WEATHER_ALARM)    {
        add_item(new menu_item_int(this, "Min Pressure (mbar)", settings.weather_alarm_min_pressure, 900, 1100, 5, true));
        add_item(new menu_item_int(this, "Falling Pressure (mbar/min)", settings.weather_alarm_pressure_rate_value, 1, 100, 1, true));
        add_item(new menu_item_int(this, "Lightning Distance NMi", settings.weather_alarm_lightning_distance, 1, 50, 1, true));
    }
};
    
struct depth_alarm_menu : public alarm_menu
{
    depth_alarm_menu() : alarm_menu(DEPTH_ALARM) {
        add_item(new menu_item_int(this, "Min Depth (m)", settings.depth_alarm_min, 1, 100, 1, true));
        add_item(new menu_item_int(this, "Decreasing Depth (m/min)", settings.depth_alarm_rate_value, 1, 100, 1, true));
    }
};

struct pypilot_alarm_menu : public alarm_menu
{
    pypilot_alarm_menu() : alarm_menu(PYPILOT_ALARM)    {
        add_item(new menu_item_bool("No Connection", settings.pypilot_alarm_noconnection));
        add_item(new menu_item_bool("Over Temperature", settings.pypilot_alarm_fault));
        add_item(new menu_item_bool("No IMU", settings.pypilot_alarm_no_imu));
        add_item(new menu_item_bool("No Motor Controller", settings.pypilot_alarm_no_motor_controller));
        add_item(new menu_item_bool("Lost Mode", settings.pypilot_alarm_lost_mode));
/*
        m_bNoRudderFeedback(false), m_bNoMotorTemperature(false),
        m_bEndOfTravel(false),
        m_bCourseError(false), m_dCourseError(20)
*/
    }
};

struct menu_choice_item : public menu_item_setting
{
    menu_choice_item(std::string _label, SettingsChoice &_setting)
        : menu_item_setting(_label), setting(_setting) {}
    
    bool isset() { return setting==label; }

    void select() {
        setting.set(label.c_str());
    }

    SettingsChoice &setting;
};

struct menu_choice : public menu
{
    menu_choice(std::string label, SettingsChoice &choice)
        : menu(label), setting(choice) {
        // This window includes Back only when it reaches the end of the list.
        // Prevent menu::render() from appending an extra, always-visible Back.
        have_back = true;
    }

    void refresh() {
        const bool changed = choices != setting.choices;
        if(changed) {
            choices = setting.choices;
            selected = setting.choice;
        }
        const int total = choices.size() + 1; // Back is the final item.
        const int count = std::min(total, landscape ? 5 : 7);
        selected = std::clamp(selected, 0, total-1);
        int first = std::clamp(offset, 0, total-count);
        if(selected < first) first = selected;
        if(selected >= first+count) first = selected-count+1;
        position = selected-first; // menu renders/selects within the visible grid.
        if(!changed && first==offset && count==visible && parent==back_parent)return;

        offset = first;
        visible = count;
        back_parent = parent;
        for(auto *item:menu_items->items)delete item;
        menu_items->items.clear();
        for(int i=offset; i<offset+visible; ++i) {
            if(i==int(choices.size()))add_item(new menu_item_menu("Back",parent));
            else add_item(new menu_choice_item(choices[i],setting));
        }
        fit();
    }
    void render() override {refresh();menu::render();}
    void select() override {refresh();menu::select();}
    void arrows(int dir) override {
        refresh();
#ifndef __linux__
        if(landscape)dir = -dir;
#endif
        buzzer_buzz(800, 50, 0);
        selected -= dir;
        if(selected < 0)selected = choices.size();
        else if(selected > int(choices.size()))selected = 0;
        refresh();
    }
    // Back calls reset() while its item is still executing select(). Defer any
    // window rebuild until next entry so that item remains alive until return.
    void reset() override {selected = setting.choice;}
    SettingsChoice &setting;
    std::vector<std::string> choices;
    int selected = 0, offset = 0, visible = 0;
    menu *back_parent = nullptr;
};

static menu *main_menu;

void menu_arrows(int dir)
{
    if (!curmenu) curmenu = main_menu;
    curmenu->arrows(dir);
}

void menu_select()
{
    if (!curmenu) curmenu = main_menu;
    curmenu->select();
    in_menu = !!curmenu;
    if(!in_menu)
        settings_store();
    buzzer_buzz(1000, 50, 0);
}

void menu_render()
{
    if(!curmenu)
        curmenu = main_menu;

    curmenu->render();
}

void menu_reset()
{
    curmenu = NULL;
    in_menu = false;
}

void menu_setup()
{
    menu *alarms = new menu("Alarms");
    alarms->menu_items->cols = landscape ? 2 : 1;
    alarms->add_menu(new anchor_alarm_menu);
    alarms->add_menu(new course_alarm_menu);
    alarms->add_menu(new speed_alarm_menu(GPS_SPEED_ALARM, settings.gps_speed_alarm, settings.gps_min_speed_alarm_knots, settings.gps_max_speed_alarm_knots));
    alarms->add_menu(new speed_alarm_menu(WIND_SPEED_ALARM, settings.wind_speed_alarm, settings.wind_min_speed_alarm_knots, settings.wind_max_speed_alarm_knots));
    alarms->add_menu(new speed_alarm_menu(WATER_SPEED_ALARM, settings.water_speed_alarm, settings.water_min_speed_alarm_knots, settings.water_max_speed_alarm_knots));
    alarms->add_menu(new weather_alarm_menu);
    alarms->add_menu(new depth_alarm_menu);
    alarms->add_menu(new pypilot_alarm_menu);

    menu *settings_menu = new menu("Settings");
    settings_menu->add_item(new menu_item_bool("use 360 degrees", settings.use_360));
    settings_menu->add_item(new menu_item_bool("use fahrenheit", settings.use_fahrenheit));
    settings_menu->add_item(new menu_item_bool("use in Hg", settings.use_inHg));
    settings_menu->add_item(new menu_item_bool("use depth ft", settings.use_depth_ft));
    settings_menu->add_menu(new menu_choice("lat/lon format", settings.lat_lon_format));

    menu *display = new menu("Display");
    display->add_item(new menu_item_int(display, "Backlight", settings.backlight, 0, 20, 1));
    if (hardware_is_rgb())
        display->add_menu(new menu_choice("Color Scheme", settings.color_scheme));
    else {
        display->add_item(new menu_item_int(display, "Contrast", settings.contrast, 0, 50, 1));
        display->add_item(new menu_item_bool("Invert", settings.invert));
    }
    display->add_item(new menu_item_int(display, "Buzzer Volume", settings.buzzer_volume, 0, 10, 1));
    //display->add_item(new menu_item_bool("Mirror", settings.mirror));
    display->add_item(new menu_item_bool("Show Status", settings.show_status));

    main_menu = new menu("Main Menu");
    main_menu->add_menu(alarms);
    main_menu->add_menu(display);
    main_menu->add_menu(settings_menu);
}
