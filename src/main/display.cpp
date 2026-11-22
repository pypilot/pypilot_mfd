/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include <math.h>
#include <esp_log.h>

#include "Arduino.h"

#include "settings.h"
#include "draw.h"
#include "display.h"
#include "ais.h"
#include "pypilot_client.h"
#include "utils.h"
#include "menu.h"
#include "history.h"
#include "buzzer.h"
#include "extio.h"
#include "wireless.h"
#include "dashboard_layout.h"
#include "dashboard_display.h"
#include "display_fields.h"
#include <mutex>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>

#define TAG "display"

// Board-specific pins are resolved by extio_setup() before display startup.
static bool display_on = true;
bool landscape = false;

std::string display_get_item_label(display_item_e item) {
    switch (item) {
    case WIND_SPEED: return "Wind Speed";
    case WIND_ANGLE: return "Wind Angle";
    case TRUE_WIND_SPEED: return "True Wind Speed";
    case TRUE_WIND_ANGLE: return "True Wind Angle";
    case GPS_SPEED: return "GPS Speed";
    case GPS_HEADING: return "GPS Heading";
    case LATITUDE: return "Lat";
    case LONGITUDE: return "Lon";
    case BAROMETRIC_PRESSURE: return "Baro Pressure";
    case AIR_TEMPERATURE: return "Air Temp";
    case RELATIVE_HUMIDITY: return "Rel Humidity";
    case AIR_QUALITY: return "Air Quality";
    case BATTERY_VOLTAGE: return "Battery Voltage";
    case WATER_SPEED: return "Water Speed";
    case WATER_TEMPERATURE: return "Water Temp";
    case COMPASS_HEADING: return "Compass Heading";
    case TRUE_HEADING: return "True Heading";
    case PITCH: return "Pitch";
    case HEEL: return "Heel";
    case DEPTH: return "Depth";
    case RATE_OF_TURN: return "Rate of Turn";
    case RUDDER_ANGLE: return "Rudder Angle";
    case LEEWAY_ANGLE: return "Leeway";
    case TIME: return "Time";
    case ROUTE_INFO: return "Route Info";
    case PYPILOT: return "pypilot";
    default: break;
    }
    return "";
}

/* ESP is esp-now
   USB is via usb
   RS422 is via isolated second serial port
   NMEA, PY and SK distinguish network NMEA, direct pypilot and Signal K
   C is computed from other data, eg: true wind
*/
const char *source_name[] = { "ESP", "USB", "RS422", "C", "NMEA", "PY", "SK" };

struct display_data_t {
    display_data_t()
        : value(NAN), time(0), source(ESP_DATA) {}

    float value;
    uint64_t time;
    data_source_e source;
};

static display_data_t display_data[DISPLAY_COUNT];
static uint64_t data_source_time[DATA_SOURCE_COUNT];

static void compute_true_wind(float wind_angle) {
    if (display_data[TRUE_WIND_ANGLE].source != COMPUTED_DATA && !isnan(display_data[TRUE_WIND_ANGLE].value))
        return;  // already have true wind from a better source

    // first try to compute from water speed
    float speed = NAN;
    if (settings.compute_true_wind_from_water)
        speed = display_data[WATER_SPEED].value;
    if (settings.compute_true_wind_from_gps && isnan(speed))
        speed = display_data[GPS_SPEED].value;

    if (isnan(speed))
        return;

    float wind_speed = display_data[WIND_SPEED].value;
    if (isnan(wind_speed))
        return;

    float rad = deg2rad(wind_angle);  // apparent wind in radians
    float windvx = wind_speed * sinf(rad), windvy = wind_speed * cosf(rad) - speed;
    float true_wind_speed = hypotf(windvx, windvy);
    float true_wind_angle = rad2deg(atan2f(windvx, windvy));

    display_data_update(TRUE_WIND_SPEED, true_wind_speed, COMPUTED_DATA);
    display_data_update(TRUE_WIND_ANGLE, true_wind_angle, COMPUTED_DATA);
}

static bool source_enabled(data_source_e source)
{
    if(source == PYPILOT_DATA) return settings.input_pypilot;
    if(source == SIGNALK_DATA) return settings.input_signalk;
    if(source == WIFI_NMEA_DATA)
        return settings.input_nmea_pypilot || settings.input_nmea_signalk ||
               settings.input_nmea_tcp_client || settings.input_nmea_tcp_server;
    return true;
}

bool display_data_accepts(display_item_e item, data_source_e source)
{
    if(item < 0 || item >= DISPLAY_COUNT || source < 0 || source >= DATA_SOURCE_COUNT ||
       !source_enabled(source)) return false;
    const auto &current = display_data[item];
    // Lower enum values have priority. A disabled or stale source yields to
    // the next input for this measurement; rejected inputs do not reach history.
    return isnan(current.value) || !source_enabled(current.source) || source <= current.source ||
           esp_timer_get_time() - current.time >= 5000000ULL;
}

void display_data_update(display_item_e item, float value, data_source_e source) {
    if(!std::isfinite(value) || !display_data_accepts(item, source)) return;
    uint64_t time = esp_timer_get_time();
#ifdef __linux__
    linux_trace_data(item, value, source_name[source]);
#endif
    history_put(item, value);
    display_data[item].value = value;
    display_data[item].time = time;
    display_data[item].source = source;
    data_source_time[source] = time;

    if (item == WIND_ANGLE)  // possibly compute true wind
        compute_true_wind(value);
}

bool display_data_get(display_item_e item, float &value) {
    if (isnan(display_data[item].value))
        return false;
    value = display_data[item].value;
    return true;
}

bool display_data_get(display_item_e item, float &value, std::string &source, uint64_t &time) {
    if (isnan(display_data[item].value))
        return false;
    value = display_data[item].value;
    source = source_name[display_data[item].source];
    time = display_data[item].time;
    return true;
}

struct display_item : public display {
    display_item(display_item_e _item)
        : item(_item) {}
    void getAllItems(std::list<display_item_e> &items) {
        items.push_back(item);
    }

    enum display_item_e item;
};

struct text_display : public display_item {
    enum class placement { unfitted, hidden, value_only, above, beside };
    text_display(display_item_e _i, std::string _units = "")
        : display_item(_i), units(_units) {
        x0 = 0;
        expanding = false;
        centered = false;
    }

    void fit() {
        ht = max_ht = h;
        fitted_text.clear();
        layout=placement::unfitted;
        label_w = label_h = label_font = 0;
        if(centered || w<=0 || h<=0)return;
        const std::string str=getLabel();
        if(str.empty())return;
        // Prefer the proportional label size, but a wide, short row can fit
        // the minimum font beside its value even when it cannot stack them.
        label_font=std::min(h,std::max(h/3-1,draw_min_font_height()));
        while(draw_set_font(label_font)) {
            label_w=draw_text_width(str);
            const int height=std::max(label_font,draw_text_height(str));
            if(label_w<=w && height<=h) { label_h=height;return; }
            --label_font;
        }
        label_w=label_h=0;
    }

    bool selectFont(const std::string &str) {
        // Cache the entire fit, not just the font: drawing must use the same
        // arrangement that passed these checks. A stable value needs no search.
        if(layout!=placement::unfitted && str==fitted_text)
            return layout!=placement::hidden && draw_set_font(ht,str);
        fitted_text=str;
        layout=placement::hidden;
        const bool want_label=!centered && label_h>0;
        for(int pass=0;pass<(want_label?2:1);++pass) {
            const bool with_label=want_label && pass==0;
            ht=max_ht;
            while(draw_set_font(ht,str)) {
                const int width=draw_text_width(str)+2;
                const int height=std::max(ht+1,draw_text_height(str));
                const bool above=label_w<=w && height+label_h<=h;
                const bool beside=width+label_w+1<=w && label_h<=h;
                if(width<=w && height<=h && (!with_label || above || beside)) {
                    wt=width;value_h=height;
                    layout=!with_label?placement::value_only:above?placement::above:placement::beside;
                    return true;
                }
                --ht;
            }
        }
        return false;
    }

    void render() {
        // determine font size to use from text needed
        if (w <= 0 || h <= 0) return;
        draw_color(text_color);
        std::string str = getText();
        x0=0;
        if(!selectFont(str))return;

        int yp = y;
        int xp;
        if (centered) {
            yp = y - value_h / 2;
            xp = x - wt / 2;  // center text over x position
            x0 = 0;
        } else {
            if (layout==placement::above) {
                xp = x + (w - wt) / 2;
                yp += label_h + (h-label_h-value_h)/2;
            } else {
                x0 = layout==placement::beside?label_w+1:0;
                xp = x + x0 + (w - x0 - wt) / 2;
                yp += (h - value_h) / 2;
            }
        }
        //printf("draw text %s %d %d %d %d %d %d %d %d\n", str.c_str(), x, y, w, h, wt, ht, xp, yp);
        draw_text(xp, yp, str);

        if (layout==placement::above || layout==placement::beside) {
            std::string label = getLabel();
            if (!label.empty()) {
                int lx = x, ly = y;
                if (layout==placement::above)
                    lx += (w-label_w)/2;
                else {
                    ++lx;
                    ly += (h-label_h)/2;
                }
                draw_set_font(label_font);
                draw_text(lx, ly, label);
            }
        }
    }

    void render_fp(float x, float y) {
        // determine font size to use from text needed
        if (w <= 0 || h <= 0) return;
        draw_color(text_color);
        std::string str = getText();

        if(!selectFont(str))
            return;

        float yp = y - value_h / 2;
        float xp = x - wt / 2;  // center text over x position

        draw_text_fp(xp, yp, str);
    }

    std::string getText() {
        float v = display_data[item].value;
        if (isnan(v))
            return "---";
        std::string s = getTextItem();
        if (w < 30 || w / h < 3 || units.empty())
            return s;
        return s + units;
    }

    virtual std::string getTextItem() = 0;

    virtual std::string getLabel() {
        return label_override.empty() ? display_get_item_label(item) : label_override;
    }

    std::string label_override;
    color_e text_color = TEXT_COLOR;
    std::string fitted_text;
    bool use_units;
    std::string units;
    int label_font;
    int wt, ht, max_ht, x0, value_h=0;
    placement layout=placement::unfitted;
    int label_w, label_h;
    bool centered;  // currently means centered over x (and no label)  maybe should change this
};

struct generic_text_display : public text_display {
    generic_text_display(display_item_e _i, const char *units, int _digits)
        : text_display(_i, units) , digits(_digits) {}

    std::string getTextItem() {
        return float_to_str(display_data[item].value, digits);
    }
    int digits;
};

struct speed_text_display : public text_display {
    speed_text_display(display_item_e _i)
        : text_display(_i, "kt") {}

    std::string getTextItem() {
        return float_to_str(display_data[item].value, display_data[item].value < 10 ? 1 : 0);
    }
};

struct angle_text_display : public generic_text_display {
    angle_text_display(display_item_e _i, int _digits = 0)
        : generic_text_display(_i, "°", _digits) {}
};

struct dir_angle_text_display : public angle_text_display {
    dir_angle_text_display(display_item_e _i, bool _has360 = false)
        : angle_text_display(_i, _has360 ? 0 : 1), has360(_has360) {
    }

    std::string getTextItem() {
        float v = display_data[item].value;
        if (isnan(v))
            return "---";
        if (settings.use_360 && has360)
            return float_to_str(resolv(v, 180), digits);

        return float_to_str(fabsf(v), digits);
    }

    void fit() {
        text_display::fit();
        ht = max_ht = h*4/5;
    }

    void render() {
        text_display::render();
        
        if ((settings.use_360 && has360) || centered)
            return;
        float v = display_data[item].value;
        if (isnan(v))
            return;
        float xa, xb;
        if (v > 0)
            xa = .95, xb = .85f;
        else if (v < 0)
            xa = .05, xb = .15f;
        else
            return;

        int w0 = w-x0;
        int x1 = x + x0 + w0 * xa, x2 = x + x0 + w0 * xb, x3 = x + x0 + w0 * (xa * 2 + xb) / 3;
        int y1 = y + h / 2, y2 = y + h * .35f, y3 = y + h * .65f;
        int t = h / 30+1;

        draw_thick_line(x1, y1, x2, y1, t);
        draw_thick_line(x1, y1+t/4, x3, y2, t);
        draw_thick_line(x3, y3, x1, y1-t/4, t);
    }
    bool has360;
};

struct temperature_text_display : public text_display {
    temperature_text_display(display_item_e _i)
        : text_display(_i) {}

    std::string getTextItem() {
        std::string s, u;
        if (settings.use_fahrenheit) {
            s = float_to_str(display_data[item].value * 9 / 5 + 32, 1);
            units = "°F";
        } else {
            s = float_to_str(display_data[item].value, 1);
            units = "°C";
        }
        return s;
    }
};

struct depth_text_display : public text_display {
    depth_text_display()
        : text_display(DEPTH) {}

    std::string getTextItem() {
        std::string s, u;
        if (settings.use_depth_ft) {
            s = float_to_str(display_data[item].value * 3.28, 1);
            units = "ft";
        } else {
            s = float_to_str(display_data[item].value, 1);
            units = "m";
        }
        return s;
    }
};

struct pressure_text_display : public text_display {
    pressure_text_display()
        : text_display(BAROMETRIC_PRESSURE), prev_time(0) {}

    std::string getTextItem() {
        float cur = display_data[item].value;
        if (settings.use_inHg)
            cur /= 33.8639;
        std::string s;
        if (w > 100)
            s = float_to_str(cur, 5);
        else if (w > 50)
            s = float_to_str(cur, 4);
        else
            s = float_to_str(cur, 3);

        if (w > 50) {
            if (prev.size() > 3) {
                if (cur < prev.front() - .005f)
                    units = "↓";
                else if (cur > prev.front() + .005f)
                    units = "↑";
                else
                    units = "~";
            } else
                units = " ";
        } else
            units = "";

        if (esp_timer_get_time() - prev_time > 60000000ULL) {
            prev.push_back(cur);
            if (prev.size() > 5)
                prev.pop_front();
            prev_time = esp_timer_get_time();
        }

        if (w > 100) {
            if (settings.use_inHg)
                units += " inHg";
            else
                units += " mbar";
        }
        //printf("prev %s %d %d\n", units.c_str(), prev.size(), w);

        return s;
    }

    static std::list<float> prev;
    uint64_t prev_time;
};

std::list<float> pressure_text_display::prev;  // static member for pressure trend

struct position_text_display : public text_display {
    position_text_display(display_item_e _i)
        : text_display(_i) {}

    std::string getTextItem() {
        return display_position_text(display_data[item].value,item==LATITUDE,units);
    }
};

struct time_text_display : public text_display {
    time_text_display()
        : text_display(TIME) {}

    std::string getTextItem() {
        return display_time_text(display_data[item].value);
    }
};

struct label_text_display : public text_display {
    label_text_display(display_item_e _i, std::string label_)
        : text_display(_i), label(label_) {}

    std::string getLabel() {
        return label;
    }

    std::string label;
};

struct float_text_display : public label_text_display {
    float_text_display(display_item_e _i, std::string label_, float &value_, int digits_)
        : label_text_display(_i, label_), value(value_), digits(digits_) {}

    std::string getTextItem() {
        return std::isfinite(value) ? float_to_str(value, digits) : "---";
    }

    float &value;
    int digits;
};

struct string_text_display : public label_text_display {
    string_text_display(display_item_e _i, std::string label_, std::string &value_)
        : label_text_display(_i, label_), value(value_) {}

    std::string getTextItem() {
        return value;
    }

    std::string &value;
};

struct pypilot_text_display : public label_text_display {
    pypilot_text_display(std::string label_, std::string key_, bool expanding_ = false, int digits_ = 1)
        : label_text_display(PYPILOT, label_), key(key_), digits(digits_) {
        expanding = expanding_;
        pypilot_watch(key);
    }

    std::string getTextItem() {
        pypilot_client_strobe();
        return pypilot_client_value(key, digits);
    }

    std::string key;
    int digits;
};

struct pypilot_command_display : public pypilot_text_display {
    pypilot_command_display()
        : pypilot_text_display("command", "ap.heading_command", true, 0) {
        pypilot_watch("ap.enabled");
    }

    std::string getTextItem() {
        pypilot_client_strobe();
        std::string x = pypilot_client_value("ap.enabled");
        if (x == "false")
            return "standby";
        return pypilot_text_display::getTextItem();
    }
};

// A data binding for the existing text renderer, not a second route renderer.
struct route_field_display : public label_text_display {
    route_field_display(const std::string &field_, const std::string &label_)
        : label_text_display(ROUTE_INFO,label_), field(field_) {}
    std::string getTextItem() override {
        float value; std::string text;
        display_field_value(field,value,text);
        return text;
    }
    std::string field;
};

struct stat_display : public display_item {
    stat_display(display_item_e _i, int range_ = -1, const std::string &label_ = "")
        : display_item(_i), range(range_), label(label_) { expanding=false; }

    int range;
    std::string label;

    void cycle_range() override {
        if (range >= 0 && ++range > DAY) range = MINUTE_5;
    }

    void selectFont(const std::string &str) {
        // based on width and height determine best font
        int ht = h;
        for (;;) {
            if (!draw_set_font(ht, str))
                return;

            int wt = draw_text_width(str);
            if (wt < w && ht < h/4)
                break;
            ht--;
        }
    }
    
    virtual void render() {
        //printf("stat display %d %d %d %d\n", x, y, w, h);
        int ht = h/4;
        std::string label = (this->label.empty() ? display_get_item_label(item) : this->label) + " Min/Max ";
        selectFont(label);
        int sw = draw_text_width(label);
        draw_color(MUTED_TEXT_COLOR);
        draw_text(x + (w - sw) / 2, y, label);

        int totalseconds;
        float high, low;
        std::list<history_element> *data = history_find(item, (range < 0 ? history_display_range : range),
                                                        totalseconds, high, low);
        std::string slow, shigh;
        int digits = 1;
        if (!data)
            slow = " --- ";
        else {
            slow = "low: " + float_to_str(low, digits);
            shigh = "high: " + float_to_str(high, digits);
        }

        draw_color(ACCENT_COLOR);
        selectFont(slow);
        sw = draw_text_width(slow);
        draw_text(x + (w - sw) / 2, y + ht, slow);
        sw = draw_text_width(shigh);
        draw_text(x + (w - sw) / 2, y + 2*ht, shigh);

        std::string history_label = history_get_label((history_range_e)(range < 0 ? history_display_range : range));
        selectFont(history_label);
        sw = draw_text_width(history_label);
        draw_color(ACCENT_COLOR);
        draw_text(x + (w - sw) / 2, y + h - ht, history_label);            
    }
};

// Layout owns x/y/w/h. Square instruments cache their drawing bounds once,
// so centering does not add work to the pixel/scanline renderers.
struct square_display : public display_item {
    square_display(display_item_e item) : display_item(item) {}
    void expand() override { w = h = std::min(w, h); }
    void fit() override {
        side = std::min(w, h);
        draw_x = x + (w - side)/2;
        draw_y = y + (h - side)/2;
    }
    int draw_x = 0, draw_y = 0, side = 0;
};

struct gauge : public square_display {
    gauge(text_display *_text, int _min_v, int _max_v, int _min_ang, int _max_ang, float _ang_step=0)
        : square_display(_text->item), text(*_text),
          min_v(_min_v), max_v(_max_v),
          min_ang(_min_ang), max_ang(_max_ang), ang_step(_ang_step) {

        nxp = 0, nyp = 0;
        nval = NAN;
        text.centered = true;
        text.text_color = GAUGE_TEXT_COLOR;
    }

    ~gauge() override { delete &text; }

    void fit() {
        square_display::fit();
        r = side / 2;

        // set text are proportional to the gauge area
        text.w = side / 1.8f;
        text.h = side / 3;
        text.fit();

        xc = draw_x + side / 2;
        yc = draw_y + side / 2;
    }

    void render_ring() {
        int thick = r / 30 + 1;
        draw_color(GAUGE_RING_COLOR);
        draw_circle(xc, yc, r, thick);
    }

    void render_tick(float angle, int u) {
        float rad = deg2rad(angle);
        float s = sinf(rad), c = cosf(rad);

        int x0 = xc + (r - u) * s;
        int y0 = yc - (r - u) * c;
        int v = 3;
        int x1 = xc + (r-1) * s;
        int xp = v * c;
        int y1 = yc - (r-1) * c;
        int yp = v * s;
        draw_triangle(x1 - xp, y1 - yp, x0, y0, x1 + xp, y1 + yp);
    }

    void render_ticks(bool text = false) {
        int th;
        th = side / 10;
        if(!draw_set_font(th))
            text = false;

        float step;
        if(ang_step)
            step = ang_step;
        else
            step = (int)(((float)max_v - min_v) / 8 + .5);
        for (float val = min_v; val <= max_v; val += step) {
            if (min_ang <= -160 && val < -160)
                break;  // avoid rendering overlapping 180

            float ival = (int)val;
            // map over range from 0 - 1
            float v = (ival - min_v) / (max_v - min_v);
            // now convert to gauge angle
            v = min_ang + v * (max_ang - min_ang);
            draw_color(MUTED_TEXT_COLOR);
            render_tick(v, side / 12);

            float rad = deg2rad(v);
            float s = sinf(rad), c = cosf(rad);
            float r1 = r - side / 10;
            int x0 = xc + r1 * s;
            int y0 = yc - r1 * c;
            //printf("gauge %d %d %f %d %f\n", x0, y0, ival, step, max_v, min_v);

            if (text) {
                std::string buf = int_to_str(abs((int)ival));
                int tsw = draw_text_width(buf);
                if (x0 > xc + side / 4)
                    x0 -= tsw;
                else if (x0 > xc - side / 4)
                    x0 -= tsw / 2;
                if (y0 > yc + side / 4)
                    y0 -= th;
                else if (y0 > yc - side / 4)
                    y0 -= th / 2;
                draw_color(MUTED_TEXT_COLOR);
                draw_text(x0, y0, buf);
            }

            if (0 && text) {  // intermediate ticks
                float iangle = val + ang_step / 2.0f;
                render_tick(iangle, side/20);
            }
        }
    }

    virtual void render_dial() {
        // draw actual arrow toward wind direction
        float val = display_data[item].value;
        nval = (val + 3 * nval) / 4;
        if (isnan(val))
            return;

        if (isnan(nval))
            nval = val;

        // map over range from 0 - 1
        float v = (nval - min_v) / (max_v - min_v);

        // now convert to gauge angle
        v = min_ang + v * (max_ang - min_ang);

        float rad = deg2rad(v);
        float s = sinf(rad), c = cosf(rad);
        float x0 = r * s;
        float y0 = -r * c;
        float u = 1 + side / 30;
        float xp = u * c;
        float yp = u * s;
        float txp = -r / 2 * s, typ = r / 3 * c;

        nxp = (txp + 15 * nxp) / 16;
        nyp = (typ + 15 * nyp) / 16;
#if 0
        text.x = xc + nxp;
        text.y = yc + nyp;
        text.render();
#else
        text.render_fp(xc + nxp, yc + nyp);
#endif

        draw_color(GAUGE_DIAL_COLOR);

        draw_triangle_fp(xc - xp, yc - yp, xc + x0, yc + y0, xc + xp, yc + yp);
    }

    void render_label() {
        std::string label = text.getLabel();
        int space1 = label.find(' '), space2 = label.rfind(' ');
        std::string label1 = space1 > 0 ? label.substr(0, space1) : label;
        std::string label2 = space2 > 0 ? label.substr(space2) : "";

        // TODO: make this nicer
        const uint8_t rgb_fonts[] = {36, 30, 24, 21, 0};
        const uint8_t mono_fonts[] = {18, 15, 13, 11, 7, 0};
        const uint8_t *fonts = hardware_is_rgb() ? rgb_fonts : mono_fonts;
        int lw1, lw2=0;
        for (int i = 0; ; i++) {
            if (!fonts[i])
                return;
            int ht = fonts[i];
            draw_set_font(ht);
            lw1 = draw_text_width(label1);
            lw2 = draw_text_width(label2);

            int x1 = -side / 2 + lw1;
            int x2 = side / 2 - lw2;
            if(x1 >= 0 || x2 <= 0)
                continue;
            int y12 = -side / 2 + (fonts[i]*9/8);
            int r1_2 = x1 * x1 + y12 * y12, r2_2 = x2 * x2 + y12 * y12;
            int mr = r * r * 9 / 10;
            // printf("%s %s   %d %d %d   %d %d %d\n", label1.c_str(), label2.c_str(), x1, x2, y12, r1_2, r2_2, mr);
            if (r1_2 > mr && r2_2 > mr)
                break;
        }
        draw_color(ACCENT_COLOR);
        draw_text(draw_x, draw_y, label1);
        draw_text(draw_x + side - lw2-1, draw_y, label2);
    }

    virtual void render() {
        draw_color(MUTED_TEXT_COLOR);
        render_ticks(side > 60);
        render_label();
        render_dial();
        render_ring();
    }

    text_display &text;

    int xc, yc, r;
    int min_v, max_v;
    bool i_ticks;
    int min_ang, max_ang;
    float ang_step;

    float nxp, nyp, nval;
};

struct wind_direction_gauge : public gauge {
    wind_direction_gauge(text_display *_text)
        : gauge(_text, -180, 180, -180, 180, 45) { ntwd = NAN; }

    void render() {
        gauge::render();
        // now compute true wind from apparent
        // render true wind indicator near ring
        float twd = display_data[TRUE_WIND_ANGLE].value;
        if(isnan(ntwd))
            ntwd = twd;
        else
            ntwd = (twd + 3 * ntwd) / 4;

        if (isnan(ntwd))
            return;

        float rad = deg2rad(ntwd);
        float s = sinf(rad), c = cosf(rad);

        float x0 = s * r, y0 = -c * r;
        float x1 = x0 * 6 / 10, y1 = y0 * 6 / 10;
        float pr = r/20;
        float xp = c * pr, yp = s * pr;
        draw_color(APPARENT_WIND_ARROW_COLOR);

        draw_triangle_fp(xc + x0 + xp, yc + y0 + yp,
                         xc + x1, yc + y1,
                         xc + x0 - xp, yc + y0 - yp);
    }

    float ntwd;
};

float boat_coords[] = { 0, -.5, .15, -.35, .2, -.25, .15, .45, -.15, .45, -.2, -.25, -.15, -.35, 0, -.5 };

struct heading_gauge : public gauge {
    heading_gauge(text_display *_text)
        : gauge(_text, 0, 350, 0, 350, 45) {} // if we put 360 it draws 360 and 0 on same place

    void render_dial() {
        float v = display_data[item].value;
        if (isnan(v))
            return;

        draw_color(TEXT_COLOR);
        float lx, ly;
        float rad = deg2rad(v);
        float s = sinf(rad), c = cosf(rad);
        for (int i = 0; i < (sizeof boat_coords) / (sizeof *boat_coords)-1; i += 2) {
            float x = boat_coords[i], y = boat_coords[i + 1];
            float x1 = (c * x - s * y) * r + xc;
            float y1 = (c * y + s * x) * r + yc;
            if (i > 0)
                draw_line_fp(x1, y1, lx, ly);

            lx = x1;
            ly = y1;
        }

        text.x = xc;
        text.y = yc;
        text.render();
    }
};

struct speed_gauge : public gauge {
    speed_gauge(text_display *_text)
        : gauge(_text, 0, 5, -135, 135), niceminmax(0), minmaxt(0) {}

    void render() {
        float v = display_data[item].value;
        int nicemax = nice_number(v);

        // auto range to nice number
        if (nicemax > max_v) {
            max_v = nicemax;
            niceminmax = nice_number(max_v, -1);
        }

        // reset timeout
        if (v > niceminmax)
            minmaxt = esp_timer_get_time();

        // if we dont exceed the next lower nice number for a minute drop the scale back down
        if (esp_timer_get_time() - minmaxt > 60 * 1000000ULL) {
            max_v = niceminmax;
            niceminmax = nice_number(max_v, -1);
        }

        if (max_v < 5)  // keep at least 5
            max_v = 5;

        //printf("maxv %f %d %d %d\n", v, nicemax, max_v, niceminmax);
        gauge::render();
    }

    int niceminmax;
    uint64_t minmaxt;
};

struct rudder_angle_gauge : public gauge {
    rudder_angle_gauge(text_display *_text)
        : gauge(_text, -60, 60, -60, 60, 20) {}
};

struct rate_of_turn_gauge : public gauge {
    rate_of_turn_gauge(text_display *_text)
        : gauge(_text, -8, 8, -90, 90) {}
};

#include "display_gps_wind.h"

struct history_display : public display_item {
    history_display(text_display *_text, bool _min_zero = true, bool _inverted = false,
                    int range_ = -1, bool vertical_ = false)
        : display_item(_text->item), text(*_text), min_zero(_min_zero), inverted(_inverted),
          range_index(range_), vertical(vertical_),
          circular(item == WIND_ANGLE || item == TRUE_WIND_ANGLE || item == COMPASS_HEADING || item == GPS_HEADING) {
        text.text_color = TEXT_COLOR;
    }
    ~history_display() override { delete &text; }

    void cycle_range() override {
        if (range_index >= 0 && ++range_index > DAY) range_index = MINUTE_5;
    }

    void fit() {
        text.x = x + w / 4;
        text.y = y+h/10;
        text.w = w * 3/5;
        text.h = h/7;
        text.fit();
    }

    void render() {
        // draw label
        draw_color(TEXT_COLOR);
#ifdef USE_U8G2
        int ht = 8;
#else
        int ht = std::max(8,(vertical ? std::min(w,h) : h)/12);
#endif
        draw_set_font(ht);

        std::string history_label = history_get_label((history_range_e)(range_index < 0 ? history_display_range : range_index));
        int sw = draw_text_width(history_label);
        draw_text(x + w - sw, y, history_label);
        text.render();

        int totalseconds;
        int64_t now;
        float high, low;
        std::list<history_element> *data = history_find(item, (range_index < 0 ? history_display_range : range_index),
                                                        totalseconds, high, low, &now);
        if (!data)
            return;

        // draw history data
        float range, minv, maxv;
        int digits = 5;
        if (circular) {
            float current = display_data[item].value;
            if (std::isfinite(current)) {
                float a = fabsf(resolv(current));
                if (angle_center == 0 && a > 120) angle_center = 180;
                else if (angle_center == 180 && a < 60) angle_center = 0;
            }
            minv = angle_center - 180;
            maxv = angle_center + 180;
            digits = 0;
        } else if (min_zero) {
            minv = 0;
            maxv = nice_number(high);
            digits = 0;
        } else {
            // extend range slightly
            float rng = high - low;
            maxv = high + rng / 8;
            minv = low - rng / 8;
            digits=3;
        }

        range = maxv - minv;
        if(range <= 0) { minv -= .5f; maxv += .5f; range = 1; }

        int lxp = -1, lyp=0;
        int64_t ltime = 0;
        float previous_value = 0;
        const int time_size = vertical ? h : w;
        const int value_size = vertical ? w : h;

        draw_color(GAUGE_TEXT_COLOR);
        for (std::list<history_element>::iterator it = data->begin(); it != data->end(); it++) {
            // The backend owns the history clock (Linux uses uptime). Keep
            // restored pre-boot samples signed and use the same clock as find().
            int64_t age = now - it->time;
            if(age < 0) continue;
            int xp = time_size - 1 - age * time_size / totalseconds;

            if (xp < 0)
                break;

            if(isnan(it->value)) 
                lxp = -1;
            else {
                float value = circular ? resolv(it->value, angle_center) : it->value;
                int yp = value_size - 1 - (value - minv) * (value_size - 1) / range;

                // if the time is sufficiently large,  insert a "gap"
                int range_timeout = totalseconds / 60;
                int dt = ltime - it->time;
                if(dt > range_timeout || (circular && fabsf(value - previous_value) > 180))
                    ; // nothing
                else
                if (lxp >= 0 && yp >= 0 && yp < value_size && lyp >= 0 && lyp < value_size) {
                    //printf("line %d %d %d %d %d\n", xp, yp, lxp, lyp, dt);
                    //if (xp - lxp < 3)
                        if (vertical)
                            draw_line(x + w-1-lyp, y + h-1-lxp, x + w-1-yp, y + h-1-xp);
                        else
                            draw_line(x + lxp, y + lyp, x + xp, y + yp);
                    //              if(abs(lxp - xp) > 100)
                    //printf("BADLINE ! %d %d %d %d %d %d %\n", cnt++, it->time, lastt, xp, lxp, yp, lyp);
                }
                lxp = xp, lyp = yp;
                ltime = it->time;
                previous_value = value;
            }
        }

        //render scale
        draw_color(TEXT_COLOR);
        draw_set_font(ht);
        if (vertical) {
            const std::string labels[] = {float_to_str(minv, digits),
                float_to_str((minv + maxv) / 2, digits+1), float_to_str(maxv, digits)};
            int scale_font = ht, widths[3];
            for (;;) {
                draw_set_font(scale_font);
                for (int i=0; i<3; ++i) widths[i] = draw_text_width(labels[i]);
                const int middle = (w-widths[1])/2;
                if ((widths[0]+2 <= middle && middle+widths[1]+2 <= w-widths[2]) || scale_font<=8)
                    break;
                --scale_font;
            }
            const int ty = y+h-scale_font, middle = (w-widths[1])/2;
            draw_text(x, ty, labels[0]);
            // Preserve the endpoints on very narrow plots where three labels
            // cannot fit at the smallest native font size.
            if (widths[0]+2 <= middle && middle+widths[1]+2 <= w-widths[2])
                draw_text(x+middle, ty, labels[1]);
            draw_text(x+w-widths[2], ty, labels[2]);
        } else {
            draw_text(x, y, float_to_str(maxv, digits));
            draw_text(x, y + h / 2 - ht/2, float_to_str((minv + maxv) / 2, digits+1));
            draw_text(x, y + h - ht, float_to_str(minv, digits));
        }

        if (h > 100) {
            draw_color(APPARENT_WIND_ARROW_COLOR);
            std::string minmax = "low: " + float_to_str(low, digits) + "  high: " + float_to_str(high, digits);
            int caption_font = ht;
            while (draw_set_font(caption_font) && draw_text_width(minmax) > w && caption_font > 8) --caption_font;
            int sw = draw_text_width(minmax);
            if (sw <= w) draw_text(x + (w - sw) / 2, y + h-ht*2, minmax);
        }
    }

    text_display &text;
    bool min_zero, inverted;
    int range_index;
    bool vertical, circular;
    int angle_center = 0;
};

// JSON pages use the existing widgets; keep rendering and formatting in one place.
static std::unique_ptr<display> display_make_ais(int range, const std::string &label);
static std::unique_ptr<display> display_make_route();
std::unique_ptr<display> display_make_widget(const std::string &type, display_item_e item,
                                           const std::string &label, int range, bool vertical, const std::string &field,
                                           color_e text_color)
{
    if (type == "ais") return display_make_ais(range, label);
    if (type == "route") return display_make_route();
    if (type == "gps_wind") return std::make_unique<gps_wind_display>();
    if (type == "pypilot") {
        const auto *info = display_pypilot_field(field);
        if (info && info->command) {
            auto view = std::make_unique<pypilot_command_display>();
            if (!label.empty()) view->label = label;
            view->text_color = text_color;
            return view;
        }
        if (info) {
            auto view = std::make_unique<pypilot_text_display>(label.empty() ? info->label : label,
                                                              info->key,info->expanding,info->digits);
            view->text_color = text_color;
            return view;
        }
    }
    if (item == ROUTE_INFO) {
        auto view = std::make_unique<route_field_display>(field,label);
        view->text_color = text_color;
        return view;
    }
    if (type == "stats")
        return std::make_unique<stat_display>(item, range, label);
    text_display *text;
    switch (item) {
    case WIND_SPEED: case TRUE_WIND_SPEED: case GPS_SPEED: case WATER_SPEED:
        text = new speed_text_display(item); break;
    case WIND_ANGLE: case TRUE_WIND_ANGLE:
        text = new dir_angle_text_display(item, true); break;
    case HEEL: case RUDDER_ANGLE: case RATE_OF_TURN:
        text = new dir_angle_text_display(item); break;
    case GPS_HEADING: case COMPASS_HEADING: case TRUE_HEADING:
        text = new angle_text_display(item); break;
    case PITCH: text = new angle_text_display(item, 1); break;
    case LEEWAY_ANGLE: text = new generic_text_display(item, "°", 1); break;
    case AIR_TEMPERATURE: case WATER_TEMPERATURE:
        text = new temperature_text_display(item); break;
    case BAROMETRIC_PRESSURE: text = new pressure_text_display(); break;
    case DEPTH: text = new depth_text_display(); break;
    case LATITUDE: case LONGITUDE: text = new position_text_display(item); break;
    case TIME: text = new time_text_display(); break;
    case RELATIVE_HUMIDITY: text = new generic_text_display(item, "%", 2); break;
    case BATTERY_VOLTAGE: text = new generic_text_display(item, "V", 2); break;
    case AIR_QUALITY: text = new generic_text_display(item, "idx", 0); break;
    default: text = new generic_text_display(item, "", 1); break;
    }
    text->label_override = label;
    text->text_color = text_color;
    if (type == "history")
        return std::make_unique<history_display>(text, item == WIND_SPEED || item == TRUE_WIND_SPEED ||
                                                 item == GPS_SPEED || item == WATER_SPEED || item == DEPTH,
                                                 false, range, vertical);
    if (type == "wind" || (type == "gauge" && (item == WIND_ANGLE || item == TRUE_WIND_ANGLE)))
        return std::make_unique<wind_direction_gauge>(text);
    if (type == "gauge" || type == "heel") {
        switch (item) {
        case WIND_SPEED: case TRUE_WIND_SPEED: case GPS_SPEED: case WATER_SPEED:
            return std::make_unique<speed_gauge>(text);
        case GPS_HEADING: case COMPASS_HEADING: case TRUE_HEADING: return std::make_unique<heading_gauge>(text);
        case RUDDER_ANGLE: return std::make_unique<rudder_angle_gauge>(text);
        case RATE_OF_TURN: return std::make_unique<rate_of_turn_gauge>(text);
        case HEEL: case PITCH: return std::make_unique<gauge>(text, -40, 40, -135, 135, 10);
        default: return std::make_unique<gauge>(text, 0, 100, -135, 135, 10);
        }
    }
    return std::unique_ptr<display>(text);
}

struct route_display : public square_display {
    route_display()
        : square_display(ROUTE_INFO) {}
    void render() {
        if (side <= 0 || side <= 0) return;
        draw_color(TEXT_COLOR);
        float scog = display_data[GPS_HEADING].value;
        float course_error = resolv(route_info.target_bearing - scog);
        int p;
        if(isnan(course_error))
            p = 0;
        else
            p = course_error / std::max(1,side / 20);
        draw_color(TEXT_COLOR);
        draw_line(draw_x + side / 2 + p - side / 8, draw_y, draw_x + side / 2 - side / 4, draw_y + side);
        draw_line(draw_x + side / 2 + p + side / 8, draw_y, draw_x + side / 2 + side / 4, draw_y + side);
        draw_line(draw_x + side / 2 + p, draw_y, draw_x + side / 2, draw_y + side);
    }
};

static std::unique_ptr<display> display_make_route() { return std::make_unique<route_display>(); }

static int ships_range = 1;
struct ais_ships_display : public display_item {
    ais_ships_display(int range = -1, const std::string &label_ = "")
        : display_item(AIS_DATA), range_index(range), label(label_) {}
    void cycle_range() override {
        if (range_index >= 0) range_index = (range_index + 1) % ais_range_count;
    }
    float plot_range() const { return ais_ranges[range_index < 0 ? ships_range : range_index]; }
    void fit() {
        // Keep a text panel even when this widget is placed in a square cell.
        if (w < h) {
            const int diameter = std::min(w, h*2/3);
            xc = x + w/2; yc = y + diameter/2; r = diameter/2 - 1;
            tx = x; ty = y + diameter; tw = w; th = h - diameter;
        } else {
            const int diameter = std::min(h, w*2/3);
            xc = x + diameter/2; yc = y + h/2; r = diameter/2 - 1;
            tx = x + diameter; ty = y; tw = w - diameter; th = h;
        }
    }

    void render_ring(float rm) {
        int thick = r / 100;
        int ri = r * rm - thick * 2;
        draw_circle(xc, yc, ri, thick);
    }

    static void text_box(std::string text, int x, int y, int w, int h, bool right = false) {
        if (w <= 0 || h <= 0) return;
        int font = h;
        // Select a font containing letters as well as numerals. Larger fonts
        // can be numeric-only; choosing one made entire mono labels disappear.
        while (draw_set_font(font, text)) {
            if (draw_text_width(text) <= w) break;
            if (font <= 8) {
                // A long ship name must not paint into the plot or next cell.
                while (!text.empty() && draw_text_width(text + "...") > w) text.pop_back();
                text += "...";
                break;
            }
            --font;
        }
        if (font < 8 || draw_text_width(text) > w) return;
        draw_text(x + (right ? w - draw_text_width(text) : 0), y + (h-font)/2, text);
    }

    void drawItem(int index, const char *label, const std::string &text) {
        // Six bounded cells: one column at the side, two below the radar.
        const int columns = tw > th ? 2 : 1, rows = 6 / columns;
        const int column = index % columns, row = index / columns;
        const int left = tx + tw*column/columns + 2;
        const int top = ty + th*row/rows;
        const int width = tw*(column+1)/columns - tw*column/columns - 4;
        const int height = th*(row+1)/rows - th*row/rows;
        const int label_height = std::max(8, height/3);
        draw_color(MUTED_TEXT_COLOR);
        text_box(label, left, top, width, label_height);
        draw_color(index==0?ACCENT_COLOR:TEXT_COLOR);
        text_box(text, left, top + label_height, width, height - label_height - 1, true);
    }

    void render_text(ship *closest, const ais_own_ship &own) {
        // Plot headings have separate bounds; they cannot overlap the panel.
        const int diameter = std::max(0, 2*r), font = std::max(8, r/7);
        draw_color(ACCENT_COLOR);
        text_box(label.empty() ? "AIS" : label, xc-r, yc-r, diameter/2, font);
        text_box(float_to_str(plot_range(), 1) + "NMi", xc, yc-r, diameter/2, font, true);
        if (tw <= 0 || th <= 0) return;
        if (!closest) {
            const std::string str = !own.valid() ? "no GPS" : !own.motion_valid() ? "no SOG/COG" : "no approach";
            draw_color(MUTED_TEXT_COLOR);
            text_box(str, tx+2, ty, tw-4, std::max(8, th/6));
            return;
        }

        drawItem(0, "Closest", closest->name.empty() ? std::to_string(closest->mmsi) : closest->name);
        drawItem(1, "CPA", float_to_str(closest->cpa, 2) + "NMi");
        const int seconds = std::max(0, int(closest->tcpa));
        const int remainder = seconds % 60;
        drawItem(2, "TCPA", std::to_string(seconds/60) + ":" + (remainder < 10 ? "0" : "") + std::to_string(remainder));
        drawItem(3, "SOG", float_to_str(closest->sog, 1) + "kts");
        drawItem(4, "COG", std::isfinite(closest->cog) ? float_to_str(closest->cog, 0) : "---");
        drawItem(5, "Distance", float_to_str(closest->dist, 2) + "NMi");
    }

    void render_ship() {
        // draw the ship
        float scog = display_data[GPS_HEADING].value;
        if(isnan(scog))
            return;

        float rad = deg2rad(scog);
        float s = sinf(rad), c = cosf(rad);
        float d = r/10;
        float x1 = xc + s*d, y1 = yc - c*d;
        float x2 = xc - s*d - c*d/3, y2 = yc + c*d - s*d/3;
        float x3 = xc - s*d + c*d/3, y3 = yc + c*d + s*d/3;

        draw_triangle_fp(x1, y1, x2, y2, x3, y3);
    }

    void render_track(const ship &target,const ais_own_ship &own,float range,float longitude_scale) {
        if(!target.track.size() || r<=0)return;
        float last_x=0,last_y=0;bool have=false;
        auto point=[&](float lat,float lon) {
            const float next_x=resolv(lon-own.lon)*longitude_scale,next_y=(lat-own.lat)*60;
            if(have) {
                float x0=last_x,y0=last_y,x1=next_x,y1=next_y;
                if(ais_clip_track(x0,y0,x1,y1,range)) {
                    const int ax=xc+lroundf(x0*r/range),ay=yc-lroundf(y0*r/range);
                    const int bx=xc+lroundf(x1*r/range),by=yc-lroundf(y1*r/range);
                    if(ax!=bx || ay!=by)draw_line_shaded(ax,ay,bx,by,7);
                }
            }
            last_x=next_x;last_y=next_y;have=true;
        };
        for(size_t i=0;i<target.track.size();++i)point(target.track[i].lat,target.track[i].lon);
        // Join to the latest reported fix without recording predicted motion.
        point(target.lat,target.lon);
    }

    void render() {
        float sr = 1 + w / 90, rp = w / 20;

        ship *closest = NULL;
        float closest_dist = INFINITY;
        const auto own = ais_get_own_ship();
        const uint64_t now = esp_timer_get_time();
        float rng = plot_range();
        const float longitude_scale=own.valid()?cosf(deg2rad(own.lat))*60:0;
        draw_color(AIS_TRACK_COLOR);
        for (std::map<int, ship>::iterator it = ships.begin(); it != ships.end(); it++) {
            ship &ship = it->second;
            if (!own.valid() || !ship.fresh(now)) continue;
            ship.track.expire(now);
            ship.compute(own.lat, own.lon, own.sog, own.cog, now);
            float dist = ship.dist;
            if (!std::isfinite(dist) || dist > rng)
                continue;

            if (ship.approaching(rng) && dist < closest_dist) {
                closest = &ship;
                closest_dist = dist;
            }
            render_track(ship,own,rng,longitude_scale);
        }

        // Keep range rings and target symbols above intersecting tracks.
        draw_color(BORDER_COLOR);
        render_ring(1);render_ring(0.5);
        for(auto &[id,ship]:ships) {
            if(!own.valid() || !ship.fresh(now) || !std::isfinite(ship.dist) || ship.dist>rng)continue;
            const float x=ship.east*r/rng,y=ship.north*r/rng;

            int x0 = xc + x, y0 = yc - y;
            if(isnan(ship.cog))
                draw_color(MUTED_TEXT_COLOR);
            else {
                if(ship.sog > 1)
                    draw_color(GAUGE_RING_COLOR);
                else
                    draw_color(TRUE_WIND_ARROW_COLOR);
            }

            if(&ship==closest)draw_color(ACCENT_COLOR);
            draw_circle(x0, y0, sr);

            if(!isnan(ship.cog)) {
                float rad = deg2rad(ship.cog);
                float s = sinf(rad), c = cosf(rad);
                int x1 = x0 + s * rp, y1 = y0 - c * rp;
                x0 += s * sr, y0 -= c * sr;
                draw_line(x0, y0, x1, y1);
            }
        }
        draw_color(TEXT_COLOR);
        render_text(closest, own);

        draw_color(GAUGE_DIAL_COLOR);
        render_ship();
    }

    int xc, yc, r;
    int tx, ty, tw, th;

    int range_index;
    std::string label;
};

static std::unique_ptr<display> display_make_ais(int range, const std::string &label)
{
    return std::make_unique<ais_ships_display>(range, label);
}

void grid_display::expand() {
    if (cols == -1) {
        rows = 1;
        cols = items.size();
    } else if (rows == -1) {
        rows = items.size() / cols;
        if (items.size() % cols)
            rows++;
    }

    if (rows == 0)
        h = 0;
    if (cols == 0)
        w = 0;
    if (!w || !h) {
        ESP_LOGW(TAG, "warning:  empty grid display");
        return;
    }

    // adjust items to fit in grid    
    int min_row_height = 10;
    int min_col_width = 10;

    int row_height[rows] = { 0 };
    int col_width[cols] = { 0 };
    bool col_expanding[cols] = { 0 };
    int remaining_height = h, remaining_rows = 0;
    std::list<display *>::iterator it;

    it = items.begin();
    for (int i = 0; i < rows && it != items.end(); i++) {
        row_height[i] = 0;
        bool row_expanding = false;
        for (int j = 0; j < cols; j++) {
            if ((*it)->h > row_height[i])
                row_height[i] = (*it)->h;
            if ((*it)->w > col_width[j])
                col_width[j] = (*it)->w;
            if ((*it)->expanding) {
                row_expanding = true;
                col_expanding[j] = true;
            }
            if (++it == items.end())
                break;
        }

        if (!row_height[i]) {
            if (!row_expanding)
                row_height[i] = min_row_height;
            else
                remaining_rows++;
        }
        remaining_height -= row_height[i];
    }

    // distribute remaining height to rows with non-text displays
    if (remaining_rows) {
        remaining_height /= remaining_rows;
        for (int i = 0; i < rows; i++) {
            if (!row_height[i])
                row_height[i] = remaining_height;
        }
    }

    // distribute remaining column width
    int remaining_width = w, remaining_cols = 0;
    for (int j = 0; j < cols; j++) {
        if (!col_width[j]) {
            if (!col_expanding[j])
                col_width[j] = min_col_width;
            else
                remaining_cols++;
        }
        remaining_width -= col_width[j];
    }

    if (remaining_cols) {
        remaining_width /= remaining_cols;
        for (int j = 0; j < cols; j++)
            if (!col_width[j])
                col_width[j] = remaining_width;
    }

    // now update expanding items with the row height and width
    it = items.begin();
    for (int i = 0; i < rows && it != items.end(); i++) {
        for (int j = 0; j < cols; j++) {
            if ((*it)->expanding) {
                if (!(*it)->w)
                    (*it)->w = col_width[j];
                if (!(*it)->h)
                    (*it)->h = row_height[i];
                (*it)->expand();
            }
            it++;
            if (it == items.end())
                break;
        }
    }

    // now redistribute any free space back to non-expanding items

    // first find the row/col widths required from fit expanding items
    for (int i = 0; i < rows; i++)
        row_height[i] = 0;
    for (int j = 0; j < cols; j++)
        col_width[j] = 0;
    it = items.begin();
    for (int i = 0; i < rows && it != items.end(); i++) {
        for (int j = 0; j < cols; j++) {
            if ((*it)->h > row_height[i])
                row_height[i] = (*it)->h;
            if ((*it)->w > col_width[j])
                col_width[j] = (*it)->w;
            it++;
            if (it == items.end())
                break;
        }
    }

    // now distribute remaining space into empty cols
    remaining_width = w, remaining_cols = cols;
    for (int j = 0; j < cols; j++)
        if (col_width[j]) {
            remaining_width -= col_width[j];
            remaining_cols--;
        }

    if (remaining_cols) {
        remaining_width /= remaining_cols;
        for (int j = 0; j < cols; j++)
            if (!col_width[j])
                col_width[j] = remaining_width;
    } else
        w -= remaining_width;

    // now distribute remaining space into empty rows
    remaining_height = h, remaining_rows = rows;
    for (int i = 0; i < rows; i++)
        if (row_height[i]) {
            remaining_height -= row_height[i];
            remaining_rows--;
        }

    if (remaining_rows) {
        remaining_height /= remaining_rows;
        for (int i = 0; i < rows; i++)
            if (!row_height[i])
                row_height[i] = remaining_height;
    } else
        h -= remaining_height;

    // Keep integer-division remainders in this grid's measured requirement.
    // A sibling may already need that full track size (e.g. page D pressure).
    int width_rounding = w, height_rounding = h;
    for (int size : col_width) width_rounding -= size;
    for (int size : row_height) height_rounding -= size;

    // Discover non-expanding sizes after the expanding widgets have fitted.
    it = items.begin();
    for (int i = 0; i < rows && it != items.end(); i++) {
        for (int j = 0; j < cols; j++) {
            if (!(*it)->w)
                (*it)->w = col_width[j];
            if (!(*it)->h)
                (*it)->h = row_height[i];
            (*it)->expand();
            it++;
            if (it == items.end())
                break;
        }
    }
    // A late-fitting nested grid may shrink. Report its final footprint,
    // rather than the rectangle tentatively assigned before that last pass.
    std::fill(row_height, row_height + rows, 0);
    std::fill(col_width, col_width + cols, 0);
    int index = 0;
    for (auto *item : items) {
        row_height[index / cols] = std::max(row_height[index / cols], item->h);
        col_width[index % cols] = std::max(col_width[index % cols], item->w);
        ++index;
    }
    w = std::max(0, width_rounding);
    h = std::max(0, height_rounding);
    for (int size : col_width) w += size ? size : min_col_width;
    for (int size : row_height) h += size ? size : min_row_height;
}

// Grow existing tracks by equal amounts. A spare pixel goes to the earlier
// eligible tracks, so native and browser layouts have identical integer bounds.
static void distribute_space(int *sizes, const bool *expanding, int count, int available)
{
    int extra = available, eligible = 0;
    for (int i = 0; i < count; ++i) {
        extra -= sizes[i];
        eligible += expanding[i];
    }
    if (extra <= 0 || !count) return;
    const bool all = !eligible;
    if (all) eligible = count;
    const int share = extra / eligible;
    int remainder = extra % eligible;
    for (int i = 0; i < count; ++i)
        if (all || expanding[i]) {
            sizes[i] += share + (remainder > 0);
            if (remainder) --remainder;
        }
}

void grid_display::redistribute()
{
    if (rows <= 0 || cols <= 0) return;
    int row_height[rows] = {0}, col_width[cols] = {0};
    bool row_expanding[rows] = {false}, col_expanding[cols] = {false};
    int index = 0;
    for (auto *item : items) {
        const int row = index / cols, col = index % cols;
        row_height[row] = std::max(row_height[row], item->h);
        col_width[col] = std::max(col_width[col], item->w);
        row_expanding[row] |= item->expanding;
        col_expanding[col] |= item->expanding;
        ++index;
    }
    // A trailing unoccupied cell in a native grid is equivalent to an explicit
    // empty JSON cell. Keep a small selectable slot, not its provisional share.
    for (int &size : row_height) if (!size) size = 10;
    for (int &size : col_width) if (!size) size = 10;
    distribute_space(row_height, row_expanding, rows, h);
    distribute_space(col_width, col_expanding, cols, w);
    auto it = items.begin();
    int item_y = y;
    for (int row = 0; row < rows; ++row) {
        int item_x = x;
        for (int col = 0; col < cols && it != items.end(); ++col, ++it) {
            display &item = **it;
            item.x = item_x; item.y = item_y;
            item.w = col_width[col]; item.h = row_height[row];
            item.redistribute();
            item_x += col_width[col];
        }
        item_y += row_height[row];
    }
}

void grid_display::fit()
{
    for (auto *item : items) item->fit();
}

void grid_display::render() {
    for (std::list<display *>::iterator it = items.begin(); it != items.end(); it++)
        (*it)->render();
}

void grid_display::add(display *item) {
    items.push_back(item);
}

void grid_display::getAllItems(std::list<display_item_e> &items_) {
    for (std::list<display *>::iterator it = items.begin(); it != items.end(); it++)
        (*it)->getAllItems(items_);
}

void grid_display::cycle_range() {
    for (auto *item : items) item->cycle_range();
}

int page_width = 160, page_height = 240;
static int page_status_height = 12, page_status_off = 4;

page::page(std::string _description)
    : description(_description) {
    w = page_width;
    h = page_height;
    cols = landscape ? 2 : 1;
}

void page::fit()
{
    const int available_width = w, available_height = h;
    expand();
    w = available_width; h = available_height;
    redistribute();
    grid_display::fit();
}

// The old C++ layouts remain only as Linux comparison/export references.
#ifdef __linux__
// mnemonics for all possible displays
#define WIND_DIR_T new dir_angle_text_display(WIND_ANGLE, true)
#define WIND_DIR_G new wind_direction_gauge(WIND_DIR_T)
#define WIND_SPEED_T new speed_text_display(WIND_SPEED)
#define WIND_SPEED_G new speed_gauge(WIND_SPEED_T)
#define WIND_SPEED_H new history_display(WIND_SPEED_T)
#define WIND_SPEED_S new stat_display(WIND_SPEED)

#define PRESSURE_T new pressure_text_display()
#define PRESSURE_H new history_display(PRESSURE_T, false)
//#define PRESSURE_S     new stat_display(BAROMETRIC_PRESSURE)
#define AIR_TEMP_T new temperature_text_display(AIR_TEMPERATURE)
#define RELATIVE_HUMIDITY_T new generic_text_display(RELATIVE_HUMIDITY, "%", 2)
#define BATTERY_VOLTAGE_T new generic_text_display(BATTERY_VOLTAGE, "V", 2)
#define AIR_QUALITY_T new generic_text_display(AIR_QUALITY, "idx", 0)

#define COMPASS_T new angle_text_display(COMPASS_HEADING)
#define COMPASS_G new heading_gauge(COMPASS_T)
#define PITCH_T new angle_text_display(PITCH, 1)
#define HEEL_T new dir_angle_text_display(HEEL)
#define RATE_OF_TURN_T new dir_angle_text_display(RATE_OF_TURN)
#define RATE_OF_TURN_G new rate_of_turn_gauge(RATE_OF_TURN_T)

#define GPS_HEADING_T new angle_text_display(GPS_HEADING)
#define GPS_HEADING_G new heading_gauge(GPS_HEADING_T)
#define GPS_SPEED_T new speed_text_display(GPS_SPEED)
#define GPS_SPEED_G new speed_gauge(GPS_SPEED_T)
#define GPS_SPEED_H new history_display(GPS_SPEED_T)
#define GPS_SPEED_S new stat_display(GPS_SPEED)
#define LATITUDE_T new position_text_display(LATITUDE)
#define LONGITUDE_T new position_text_display(LONGITUDE)
#define TIME_T new time_text_display()

#define DEPTH_T new depth_text_display()
#define DEPTH_H new history_display(DEPTH_T)
//#define DEPTH_S        new stat_display(DEPTH)

#define RUDDER_ANGLE_T new dir_angle_text_display(RUDDER_ANGLE)
#define RUDDER_ANGLE_G new rudder_angle_gauge(RUDDER_ANGLE_T)

#define WATER_SPEED_T new speed_text_display(WATER_SPEED)
#define WATER_SPEED_G new speed_gauge(WATER_SPEED_T)
#define WATER_SPEED_H new history_display(WATER_SPEED_T)
#define WATER_SPEED_S new stat_display(WATER_SPEED)
#define WATER_TEMP_T new temperature_text_display(WATER_TEMPERATURE)

static bool native_square_layout() {
    const float aspect=float(page_width)/std::max(1,page_height);
    return aspect>.7f && aspect<1.4f;
}

struct pageA : public page {
    pageA()
        : page("Wind gauges with stats") {
        add(WIND_DIR_G);
        grid_display *d = new grid_display(this, landscape ? 1 : 2);
        d->expanding = false;
        d->add(WIND_SPEED_G);
        d->add(WIND_SPEED_S);
    }
};

struct pageB : public page {
    pageB()
        : page("Wind Speed Gauge") {
        add(WIND_SPEED_G);
        grid_display *d = new grid_display(this);
        d->expanding = false;
        d->add(WIND_DIR_T);
        d->add(WIND_SPEED_S);
    }
};

struct pageC : public page {
    pageC()
        : page("Wind Speed history") {
        add(WIND_SPEED_H);
        cols = 1;
    }
};

struct pageD : public page {
    pageD()
        : page("Wind gauges with weather text") {
        if(native_square_layout()) {
            cols=2;
            grid_display *gauges=new grid_display(this,1);
            gauges->add(WIND_DIR_G);
            gauges->add(WIND_SPEED_G);
            grid_display *weather=new grid_display(this,1);
            weather->expanding=false;
            weather->add(PRESSURE_T);
            weather->add(AIR_TEMP_T);
            weather->add(RELATIVE_HUMIDITY_T);
            weather->add(BATTERY_VOLTAGE_T);
            weather->add(AIR_QUALITY_T);
            return;
        }
        cols = landscape ? 1 : 2;

        grid_display *d = new grid_display(this, landscape ? 2 : 1);

        d->add(WIND_DIR_G);
        d->add(WIND_SPEED_G);

        grid_display *u;
        if(landscape) {
            grid_display *t = new grid_display(this, 2);
            t->expanding = false;
            display *pd = PRESSURE_T;
            pd->w = w/3;
            t->add(pd);
            u = new grid_display(t, 2);
        } else {
            u = new grid_display(this, 1);
            u->expanding = false;
        }
        u->add(AIR_TEMP_T);
        u->add(RELATIVE_HUMIDITY_T);
        u->add(BATTERY_VOLTAGE_T);
        u->add(AIR_QUALITY_T);
    }
};

struct pageE : public page {
    pageE()
        : page("Wind and IMU text") {
        grid_display *d = new grid_display(this, landscape ? 1 : 2);
        if(landscape && !native_square_layout())d->w=w*2/5;
        d->add(WIND_DIR_T);
        d->add(WIND_SPEED_T);
        grid_display *e = new grid_display(this, landscape ? 1 : 2);
        e->add(COMPASS_T);
        e->add(RATE_OF_TURN_T);
        e->add(PITCH_T);
        e->add(HEEL_T);
    }
};

struct pageF : public page {
    pageF()
        : page("Compass Gauge with inertial information") {
        add(COMPASS_G);
        grid_display *d = new grid_display(this, landscape ? 1 : 2);
        d->expanding = false;
        d->add(RATE_OF_TURN_G);

        grid_display *e = new grid_display(d);
        e->expanding = false;
        e->add(PITCH_T);
        e->add(HEEL_T);
    }
};

struct pageG : public page {
    pageG()
        : page("GPS Gauges") {
        add(GPS_HEADING_G);
        add(GPS_SPEED_G);
        if (landscape) {
            add(LATITUDE_T);
            add(LONGITUDE_T);
        }
    }
};

struct pageH : public page {
    pageH()
        : page("GPS speed gauges with position/time text") {
        add(GPS_SPEED_G);
        grid_display *d = new grid_display(this);
        d->expanding = false;
        if(landscape) {
            d->add(GPS_HEADING_T);
            d->add(GPS_SPEED_S);
            d->add(TIME_T);
        } else {
            d->cols = 2;
            d->add(GPS_SPEED_S);
            grid_display *text = new grid_display(d, 1);
            text->expanding = false;
            text->add(GPS_HEADING_T);
            text->add(TIME_T);
        }
    }
};

struct pageI : public page {
    pageI()
        : page("Wind and GPS speed gauge") {
        add(WIND_DIR_G);
        grid_display *d = new grid_display(this, landscape ? 1 : 2);
        d->expanding = false;

        d->add(WIND_SPEED_G);
        if (landscape) {
            d->add(WIND_DIR_T);
            d->add(GPS_SPEED_T);
            d->add(GPS_HEADING_T);
        } else
            d->add(GPS_SPEED_G);
    }
};


struct pageJ : public page {
    pageJ()
        : page("Wind Speed and GPS speed") {
        add(WIND_SPEED_G);
        add(GPS_SPEED_G);
    }
};

struct pageK : public page {
    pageK()
        : page("GPS speed gauge and history") {
        add(GPS_SPEED_G);
        display *gps_speed_history = GPS_SPEED_H;
        gps_speed_history->expanding = false;

        add(gps_speed_history);
    }
};

struct pageL : public page {
    pageL()
        : page("GPS heading/speed text large") {
        cols = 1;
        add(GPS_HEADING_T);
        add(GPS_SPEED_T);
        if(!landscape) {
            grid_display *d = new grid_display(this);
            d->expanding = false;
            d->add(LATITUDE_T);
            d->add(LONGITUDE_T);
            d->add(TIME_T);
        }
    }
};

struct pageM : public page {
    pageM()
        : page("Wind gauges, GPS and inertial text ") {
        cols = 1;
        grid_display *d = new grid_display(this, 2);
        d->add(WIND_DIR_G);
        d->add(WIND_SPEED_G);
        
        grid_display *e = new grid_display(this, landscape ? 3 : 2);
        e->expanding = false;
        e->add(PRESSURE_T);
        e->add(AIR_TEMP_T);
        e->add(COMPASS_T);
        e->add(RATE_OF_TURN_T);
        if(!landscape)
            e->add(PITCH_T);
        e->add(HEEL_T);
        e->add(GPS_HEADING_T);
        e->add(GPS_SPEED_T);
        e->add(LATITUDE_T);
        e->add(LONGITUDE_T);
    }
};

struct pageN : public page {
    pageN()
        : page("Depth text and history") {
        display *depth_t = DEPTH_T;
        if (!landscape)
            depth_t->h = h / 3;  // expand to 1/3rd of height of area;
        add(depth_t);
        add(DEPTH_H);
    }
};

struct pageO : public page {
    pageO()
        : page("Rudder angle and compass gauges") {
        add(RUDDER_ANGLE_G);
        add(COMPASS_G);
    }
};

struct pageP : public page {
    pageP()
        : page("wind, rudder, compass gauges") {
        if (landscape) {
            cols = 3;
            grid_display *d = new grid_display(this);
            d->add(WIND_DIR_G);
            d->add(WIND_SPEED_G);

            grid_display *e = new grid_display(this);
            e->add(PRESSURE_T);
            e->add(AIR_TEMP_T);
            e->add(PITCH_T);
            e->add(HEEL_T);

            grid_display *f = new grid_display(this);
            f->add(RUDDER_ANGLE_G);
            f->add(COMPASS_G);
        } else {
            cols = 2;
            add(WIND_DIR_G);
            add(WIND_SPEED_G);
            add(RUDDER_ANGLE_G);
            add(COMPASS_G);

            add(PRESSURE_T);
            add(AIR_TEMP_T);
            add(PITCH_T);
            add(HEEL_T);
        }
    }
};

struct pageQ : public page {
    pageQ()
        : page("water speed and history") {
        add(WATER_SPEED_G);
        grid_display *d = new grid_display(this);
        d->add(WATER_SPEED_H);
        d->add(WATER_TEMP_T);
    }
};

struct pageR : public page {
    pageR()
        : page("water and gps speed gauge") {
        add(WATER_SPEED_G);
        add(GPS_SPEED_G);
    }
};

struct pageS : public page {
    pageS()
        : page("water and gps speed text") {
        add(WATER_SPEED_T);
        add(WATER_SPEED_S);
        add(GPS_SPEED_T);
        add(GPS_SPEED_S);
    }
};

struct pageT : public page {
    pageT()
        : page("all sensor text") {
        cols = landscape ? 3 : 2; 
        add(WIND_DIR_T);
        add(WIND_SPEED_T);
        add(PRESSURE_T);
        add(AIR_TEMP_T);
        add(PITCH_T);
        add(HEEL_T);
        add(COMPASS_T);
        add(RATE_OF_TURN_T);
        add(GPS_HEADING_T);
        add(GPS_SPEED_T);
        add(LATITUDE_T);
        add(LONGITUDE_T);
        add(DEPTH_T);
        add(RUDDER_ANGLE_T);
        add(WATER_SPEED_T);
        if (!landscape)
            add(WATER_TEMP_T);
    }
};

struct pageU : public page {
    pageU()
        : page("route display"), vmg(NAN) {
        add(new route_display());
        grid_display *d = new grid_display(this, landscape ? 1 : 2);
        d->expanding=false;
        d->add(new float_text_display(ROUTE_INFO, "XTE", route_info.xte, 1));
        d->add(new float_text_display(ROUTE_INFO, "BRG", route_info.brg, 0));
        d->add(new float_text_display(ROUTE_INFO, "VMG", vmg, 0));
        d->add(new string_text_display(ROUTE_INFO, "RNG", srng));
        d->add(new string_text_display(ROUTE_INFO, "TTG", sttg));
    }

    void render() {
        const auto &route = display_route_values();
        vmg = route.vmg; srng = route.range; sttg = route.ttg;

        page::render();
    }

    std::string srng, sttg;
    float vmg;
};

struct pageV : public page {
    pageV()
        : page("AIS display") {
        add(new ais_ships_display(0)); // 0.5 nmi, matching the saved default.
    }
};

struct pageW : public page {
    pageW()
        : page("pypilot statistics") {
        cols = 1;
        grid_display *d = new grid_display(this, landscape ? 2 : 1);
        d->add(new pypilot_text_display("heading", "ap.heading", true, 0));
        d->add(new pypilot_command_display());
        //add(new pypilot_text_display("command", "ap.heading_command", true));
        grid_display *e = new grid_display(this, landscape ? 2 : 1);
        e->add(new pypilot_text_display("mode", "ap.mode"));
        e->add(new pypilot_text_display("profile", "profile"));
        //add(new pypilot_text_display("uptime", "imu.uptime"));
        e->add(new pypilot_text_display("runtime", "ap.runtime"));
        e->add(new pypilot_text_display("watts", "servo.watts"));
        e->add(new pypilot_text_display("amp hours", "servo.amp_hours"));
        e->add(new pypilot_text_display("rudder", "rudder.angle"));
        e->add(new pypilot_text_display("voltage", "servo.voltage"));
        e->add(new pypilot_text_display("motor T", "servo.motor_temp"));
        e->add(new pypilot_text_display("controller T", "servo.controller_temp"));
    }

    void render() {
        page::render();
        pypilot_client_strobe();  // indicate we need pypilot data
    }
};

struct pageX : public page {
    pageX()
        : page("Barometric Pressure history") {
        add(PRESSURE_H);
        display *temperature=AIR_TEMP_T;
        if(landscape && !native_square_layout())temperature->h=h/10;
        add(temperature);
        cols = 1;
    }
};

struct pageY : public page {
    pageY()
        : page("GPS Wind Display") {
        add(new gps_wind_display);
        cols = 1;
        if(!native_square_layout()) {
            if(landscape)cols=2;
            grid_display *data=new grid_display(this,landscape?1:2);
            data->expanding=false;
            auto *awa=WIND_DIR_T;awa->label_override="AWA";data->add(awa);
            auto *aws=WIND_SPEED_T;aws->label_override="AWS";data->add(aws);
            if(landscape)data->add(DEPTH_T);
            data->add(new route_field_display("route_bearing","BRG"));
            data->add(new route_field_display("route_range","RNG"));
        }
    }
};

#include <stdexcept>
#include "../linux/native_pages.inc"
#endif

static std::vector<page *> pages;
// JSON pages are ordinary page objects; their loaders own the widget trees.
static std::vector<std::unique_ptr<dashboard_display>> dashboard_displays;
route_info_t route_info;
static std::vector<page_info> display_pages;
static std::mutex pages_mutex;
#ifdef __linux__
static std::vector<page *> reference_pages;
#endif
static unsigned dashboard_revision = 0;

std::vector<page_info> display_get_pages()
{
    std::lock_guard<std::mutex> guard(pages_mutex);
    return display_pages;
}

static bool page_enabled(const page_info &p)
{
    return !p.dashboard_id.empty() && settings_page_enabled(p.letter);
}

// Called on the display task only. Web saves just publish a revision; they
// never replace widgets while the LCD is rendering them.
static void reload_dashboard_pages()
{
    unsigned revision;
    rapidjson::Document config;
    auto json = dashboard_load_layout(&revision);
    if (config.Parse<rapidjson::kParseIterativeFlag>(json.c_str()).HasParseError()) return;
    const auto letters = dashboard_page_letters(config["pages"]);
    std::vector<std::unique_ptr<dashboard_display>> replacements;
    for (const auto &definition : config["pages"].GetArray()) {
        auto p = std::make_unique<dashboard_display>(definition);
        p->view().fit();
        replacements.push_back(std::move(p));
    }
    std::lock_guard<std::mutex> guard(pages_mutex);
    const int previous_page = settings.cur_page;
    const std::string previous_enabled = settings.enabled_dashboard_pages;
    std::vector<std::string> ids;
    for (const auto &p : replacements) ids.push_back(p->id);
    settings_dashboard_pages(ids,letters);
    std::string selected;
    if (settings.cur_page >= 0 && settings.cur_page < int(display_pages.size()))
        selected = display_pages[settings.cur_page].dashboard_id;
    pages.clear();
    display_pages.clear();
    dashboard_displays = std::move(replacements);
    for (size_t i = 0; i < dashboard_displays.size(); ++i) {
        auto &p = *dashboard_displays[i];
        display_pages.emplace_back(std::to_string(i+1), p.view().description, p.id, letters[i]);
        display_pages.back().enabled = page_enabled(display_pages.back());
        pages.push_back(&p.view());
        if (p.id == selected) settings.cur_page = i;
    }
    if (!selected.empty() && std::none_of(display_pages.begin(), display_pages.end(),
        [&](const page_info &p) { return p.dashboard_id == selected; })) settings.cur_page = 0;
    dashboard_revision = revision;
    if (settings.dashboard_navigation_v2 &&
        (settings.cur_page != previous_page || settings.enabled_dashboard_pages != previous_enabled))
        settings_store();
}

static int dashboard_index(const std::string &id)
{
    std::string letter = id;
    for (auto &c : letter) if (c>='a' && c<='z') c -= 'a'-'A';
    for (size_t i = 0; i < display_pages.size(); ++i)
        if (display_pages[i].letter == letter) return i;
    // Keep stored IDs valid for scripts; a letter always takes precedence.
    for (size_t i = 0; i < display_pages.size(); ++i)
        if (display_pages[i].dashboard_id == id) return i;
    return -1;
}

void display_refresh_dashboard_pages()
{
    if (dashboard_revision != dashboard_layout_revision()) reload_dashboard_pages();
    if (!in_menu) display_change_page(0);
}

bool display_select_dashboard(const std::string &id, bool enable)
{
    std::lock_guard<std::mutex> guard(pages_mutex);
    const int index = dashboard_index(id);
    if (index < 0) return false;
    auto &p = display_pages[index];
    if (enable) {
        settings_dashboard_enable(p.dashboard_id, true);
        p.enabled = true;
    } else if (!page_enabled(p)) return false;
    settings.cur_page = index;
    in_menu = false;
    if (enable) settings_store();
    return true;
}

bool display_disable_dashboard(const std::string &id)
{
    std::lock_guard<std::mutex> guard(pages_mutex);
    const int index = dashboard_index(id);
    if (index < 0) return false;
    auto &p = display_pages[index];
    if (page_enabled(p)) {
        settings_dashboard_enable(p.dashboard_id, false);
        p.enabled = false;
        if (!in_menu) display_change_page(0);
        settings_store();
    }
    return true;
}

std::string display_dashboard_geometry()
{
    std::lock_guard<std::mutex> guard(pages_mutex);
    rapidjson::StringBuffer b;
    rapidjson::Writer<rapidjson::StringBuffer> out(b);
    out.StartObject();out.Key("width");out.Int(page_width);out.Key("height");out.Int(page_height);
    out.Key("selected");out.Int(settings.cur_page);out.Key("pages");out.StartArray();
    for (const auto &p : dashboard_displays) {
        auto json=p->geometry();
        out.RawValue(json.c_str(),json.size(),rapidjson::kObjectType);
    }
    out.EndArray();
#ifdef __linux__
    // Development probe: compare JSON pages with the original A-Y trees.
    auto geometry = [&](auto &&self, display *d) -> void {
        out.StartObject(); out.Key("rect"); out.StartArray();
        for (int n : {d->x, d->y, d->w, d->h}) out.Int(n);
        out.EndArray(); out.Key("expanding"); out.Bool(d->expanding);
        if (auto *grid = dynamic_cast<grid_display *>(d)) {
            out.Key("rows"); out.Int(grid->rows); out.Key("cols"); out.Int(grid->cols);
            out.Key("cells"); out.StartArray();
            for (auto *child : grid->items) self(self, child);
            for (size_t n=grid->items.size(); n<size_t(grid->rows*grid->cols); ++n) out.Null();
            out.EndArray();
        }
        out.EndObject();
    };
    out.Key("builtins"); out.StartArray();
    for (auto *p : reference_pages) geometry(geometry, p);
    out.EndArray();
#endif
    out.EndObject();return b.GetString();
}

#ifdef __linux__
static char page_chr = 'A';
static void add_reference(page *p) {
    capture_native_page(p,page_chr++);
    p->fit();
    reference_pages.push_back(p);
}
#endif

void display_auto() {
    if (dashboard_revision != dashboard_layout_revision()) reload_dashboard_pages();
    std::lock_guard<std::mutex> guard(pages_mutex);
    std::string selected;
    for (size_t i = 0; i < pages.size(); i++) {
        std::list<display_item_e> items;
        pages[i]->getAllItems(items);
        bool enabled = !items.empty();
        for (std::list<display_item_e>::iterator jt = items.begin(); jt != items.end(); jt++)
            if (isnan(display_data[*jt].value) || !source_enabled(display_data[*jt].source)) {
                enabled = false;
                break;
            }
        display_pages[i].enabled = enabled;
        if (enabled) {
            if (!selected.empty()) selected += ',';
            selected += display_pages[i].letter;
        }
    }
    settings_select_pages(selected);
    settings_store();
}

// return a list of all possible display items for enabled pages
void display_items(std::list<display_item_e> &items) {
    std::map<display_item_e, bool> map_items;
    for (int i = 0; i < pages.size(); i++) {
        std::list<display_item_e> page_items;
        if (!display_pages[i].enabled)
            continue;
        pages[i]->getAllItems(items);
        for (std::list<display_item_e>::iterator jt = page_items.begin(); jt != page_items.end(); jt++)
            map_items[*jt] = true;
    }

    for (std::map<display_item_e, bool>::iterator it = map_items.begin(); it != map_items.end(); it++)
        items.push_back(it->first);
}

static void setup_analog_pins() {
#ifndef __linux__
    analogReadResolution(12);
    gpio_hold_dis(static_cast<gpio_num_t>(hardware.backlight));
    if (!ledcAttachChannel(hardware.backlight, 200, 10, 3))
        ESP_LOGE(TAG, "Backlight PWM initialization failed");
#endif
}

static bool over_temperature = false;
static void read_analog_pins() {
#ifndef __linux__
    over_temperature = temperatureRead() > 75;
    static bool backlight_on = true;
    if (!hardware_is_rgb() && hardware.photo_resistor >= 0) {
        const int light = analogRead(hardware.photo_resistor);
        if (backlight_on && light > 3900) backlight_on = false;
        else if (!backlight_on && light < 3400) backlight_on = true;
    }
    const int duty = display_on && backlight_on ?
        1 + settings.backlight * settings.backlight * 5 / 2 : 0;
    ledcWriteChannel(3, duty);
#endif
}

static int rotation;
void display_set_mirror_rotation(int r) {
    rotation = settings.rotation;
    // if 4, get from accelerometers
    if (rotation == 4)
        rotation = r;
}

bool display_toggle(bool on) {
    if(on)
        display_on = true;
    else
        display_on = !display_on;

#ifdef __linux__
    linux_display_power(display_on);
#else
    if (display_on) {
        gpio_hold_dis(static_cast<gpio_num_t>(hardware.backlight));
        read_analog_pins();
    } else {
        ledcWriteChannel(3, 0);
        gpio_hold_en(static_cast<gpio_num_t>(hardware.backlight));
    }
#endif

    return display_on;
}

static uint64_t display_data_timeout[DISPLAY_COUNT];
static bool layout_show_status;

static void display_page_size()
{
    landscape = rotation == 0 || rotation == 2;
    page_width = landscape ? DRAW_LCD_H_RES : DRAW_LCD_V_RES;
    page_height = landscape ? DRAW_LCD_V_RES : DRAW_LCD_H_RES;
    page_status_height = (DRAW_LCD_V_RES + 21) / 10.6;
    page_status_off = (DRAW_LCD_V_RES + 160) / 80;
    if (settings.show_status) page_height -= page_status_height - page_status_off;
#ifdef __linux__
    if(host_options.square_layout) {
        // Exercise the dashboard's representative square aspect inside the
        // existing framebuffer, without changing either board's resolution.
        page_width=std::min(page_width,page_height);
        page_height=page_width*10/11;
        landscape=true;
    }
#endif
    layout_show_status = settings.show_status;
}

static void refit_dashboard_pages()
{
    unsigned revision;
    rapidjson::Document config;
    auto json = dashboard_load_layout(&revision);
    if (config.Parse<rapidjson::kParseIterativeFlag>(json.c_str()).HasParseError()) return;
    if (revision != dashboard_revision) {
        reload_dashboard_pages();
        return;
    }
    std::lock_guard<std::mutex> guard(pages_mutex);
    for (size_t i = 0; i < dashboard_displays.size(); ++i)
        dashboard_displays[i]->refit(config["pages"][i]);
}

void display_setup() {
#ifndef __linux__
    gpio_hold_dis(static_cast<gpio_num_t>(hardware.backlight));
#endif
    for(int i=0; i<DISPLAY_COUNT; i++) {
        display_data_timeout[i] = 5e6;
        display_data[i].value = NAN; // no data
    }

    display_data_timeout[BAROMETRIC_PRESSURE] = 30e6;
    display_data_timeout[AIR_TEMPERATURE] = 30e6;
    display_data_timeout[RELATIVE_HUMIDITY] = 30e6;
    display_data_timeout[AIR_QUALITY] = 30e6;
    display_data_timeout[BATTERY_VOLTAGE] = 30e6;

    display_data_timeout[ROUTE_INFO] = 10e6;
    display_data_timeout[PYPILOT] = 10e6;
    
    ESP_LOGI(TAG, "display_setup %d\n", rotation);

    
    display_page_size();
#ifdef __linux__
    // Keep page definitions available to the web/console without a framebuffer.
    if (host_options.render_display)
#endif
        draw_setup(rotation);

    std::unique_lock<std::mutex> guard(pages_mutex);
    pages.clear();
    dashboard_displays.clear();
    display_pages.clear();
#ifdef __linux__
    for (auto *p : reference_pages) delete p;
    reference_pages.clear();
    page_chr = 'A';
    reset_native_pages();
    // These definitions are not part of the LCD page list.
    add_reference(new pageA);
    add_reference(new pageB);
    add_reference(new pageC);
    add_reference(new pageD);
    add_reference(new pageE);
    add_reference(new pageF);
    add_reference(new pageG);
    add_reference(new pageH);
    add_reference(new pageI);
    add_reference(new pageJ);
    add_reference(new pageK);
    add_reference(new pageL);
    add_reference(new pageM);
    add_reference(new pageN);
    add_reference(new pageO);
    add_reference(new pageP);
    add_reference(new pageQ);
    add_reference(new pageR);
    add_reference(new pageS);
    add_reference(new pageT);
    add_reference(new pageU);
    add_reference(new pageV);
    add_reference(new pageW);
    add_reference(new pageX);
    add_reference(new pageY);

#endif
    guard.unlock();
    reload_dashboard_pages();
    if (!settings.dashboard_navigation_v2) {
        // Previously cur_page included 25 C++ references before JSON pages.
        // Retain a saved JSON selection, or map a native letter to its JSON page.
        const int previous = settings.cur_page;
        if (previous >= 25) settings.cur_page = previous-25;
        else if (previous >= 0) {
            const std::string builtin = "display_"+std::string(1,char('a'+previous));
            settings.cur_page = 0;
            for (size_t i=0; i<dashboard_displays.size(); ++i)
                if (dashboard_displays[i]->builtin == builtin) { settings.cur_page=i; break; }
        }
        settings.dashboard_navigation_v2 = true;
        settings_store();
    }

    setup_analog_pins();
    display_toggle(true);
}

static unsigned int cur_page()
{
    if (settings.cur_page >= (int)display_pages.size())
        settings.cur_page = 0;
    else if (settings.cur_page < 0)
        settings.cur_page = display_pages.size() - 1;
    return settings.cur_page;
}

void display_change_page(int dir) {
#ifndef __linux__
    // Physical button directions follow the board's orientation. Linux keys
    // already express logical up/down and must not change with rotation.
    if (rotation == 1 || rotation == 2)
        dir = -dir;
#endif

    if (in_menu) {
        menu_arrows(dir);
        return;
    }

    if (dir == 0) {
        if (settings.cur_page >= 0 && settings.cur_page < int(display_pages.size()) &&
            display_pages[settings.cur_page].enabled)
            return;
        dir = 1;
    } else
        buzzer_buzz(500, 20, 0);

    if (settings.cur_page < 0 || settings.cur_page >= int(display_pages.size()))
        settings.cur_page = dir > 0 ? -1 : int(display_pages.size());
    size_t looped = 0;
    while (looped < display_pages.size()) {
        settings.cur_page += dir;
        if (settings.cur_page >= int(display_pages.size())) settings.cur_page = 0;
        if (settings.cur_page < 0) settings.cur_page = display_pages.size()-1;
        looped++;
        if (display_pages[cur_page()].enabled) {
            ESP_LOGI(TAG, "display changed to page %s (%s)\n", display_pages[cur_page()].name.c_str(),
                     display_pages[cur_page()].description.c_str());
            return;
        }
    }

    settings.cur_page = -1; // Keep disabled pages disabled, including when none are enabled.
}

void display_menu_scale() {
    if (in_menu)
        menu_select();
    else {
        buzzer_buzz(800, 20, 0);
        
        if (++history_display_range >= 3) // show 5m 1h 24h
            history_display_range = 0;

        // Built-in widgets follow the global range; JSON widgets start with
        // their configured range and cycle independently on the active page.
        if (settings.cur_page >= 0 && settings.cur_page < int(pages.size()))
            pages[settings.cur_page]->cycle_range();

        if (++ships_range >= ais_range_count)
            ships_range = 0;
    }
}

static void render_status() {
    draw_color(TEXT_COLOR);
    const page_info *current = settings.cur_page >= 0 && settings.cur_page < int(display_pages.size()) ?
        &display_pages[settings.cur_page] : nullptr;
    const int height = (landscape ? DRAW_LCD_V_RES : DRAW_LCD_H_RES) - page_height;
    static const std::string alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
    int font = page_status_height;
    // Font sizes are nominal: descenders can extend below them. Fit the actual
    // glyphs into the status strip so full descriptions aren't cut off.
    while (draw_set_font(font, alphabet)) {
        if (draw_text_height(alphabet) <= height &&
            (!current || draw_text_height(current->description) <= height)) break;
        --font;
    }

    int y = page_height;
    char wifi[] = "WIFI";
    if (wifi_connected)
        draw_text(0, y, wifi);

    int x = wifi_connected ? draw_text_width(wifi) + 15 : 0;
    const int right = current ? page_width - draw_text_width(current->letter) - 6 : page_width;
    // show data source
    uint64_t t0 = esp_timer_get_time();

    for (int i = 0; i < DATA_SOURCE_COUNT; i++) {
        uint64_t dt = t0 - data_source_time[i];
        if (data_source_time[i] && dt < 5000000ULL) {
            const int width = draw_text_width(source_name[i]);
            if (x + width > right) continue;
            draw_text(x, y, source_name[i]);
            x += width + 5;
            //if (i == WIFI_NMEA_DATA)
            //draw_text(x, y, get_wifi_data_str());
        }
    }

    if (!current) return;
    const std::string &label = draw_text_width(current->description) <= page_width-x-1 ?
        current->description : current->letter;
    draw_text(page_width - draw_text_width(label) - 1, y, label);
}

#ifdef __linux__
display *display_render_widget_for_test(size_t index, const std::vector<size_t> &path)
{
    display *item = index < reference_pages.size() ? reference_pages.at(index) : pages.at(index-reference_pages.size());
    for (size_t cell : path) {
        auto *grid = dynamic_cast<grid_display *>(item);
        if (!grid || cell >= grid->items.size()) throw std::runtime_error("Invalid widget path");
        auto it = grid->items.begin();
        std::advance(it, cell);
        item = *it;
    }
    // Compare drawing itself at a common origin. Moving a widget can change
    // clipping at screen edges or floating-point rasterization by one pixel.
    const bool square = dynamic_cast<gauge *>(item) ||
                        dynamic_cast<gps_wind_display *>(item) ||
                        dynamic_cast<route_display *>(item);
    const int side = std::min(item->w, item->h);
    item->x = square ? -(item->w-side)/2 : 0;
    item->y = square ? -(item->h-side)/2 : 0;
    item->fit();
    draw_clear(true); draw_color(TEXT_COLOR);
    item->render();
    draw_send_buffer();
    return item;
}

void display_render_page_for_test(size_t index, bool mask_status)
{
    page *view = index < reference_pages.size() ? reference_pages.at(index) : pages.at(index-reference_pages.size());
    settings.cur_page = index < reference_pages.size() ? int(index) : int(index-reference_pages.size());
    draw_clear(true); draw_color(TEXT_COLOR);
    view->render();
    if (settings.show_status) {
        render_status();
        if (mask_status) {
            draw_color(DISPLAY_BACKGROUND_COLOR);
            draw_box(0,page_height,page_width,(rotation%2?hardware.width:hardware.height)-page_height);
        }
    }
    draw_send_buffer();
}
#endif

void data_timeout() {
    uint64_t t = esp_timer_get_time();
    for (int i = 0; i < DISPLAY_COUNT; i++)
        if (!source_enabled(display_data[i].source) ||
            t + 100000ULL - display_data[i].time > display_data_timeout[i]) {
            //if(!isnan(display_data[i].value))
            //  printf("timeout %ld %ld %d\n", t0, display_data[i].time, i);
            if(!isnan(display_data[i].value)) {
                history_put((display_item_e)i, NAN); // ensure history shows lack of data
                display_data[i].value = NAN;  // timeout if no data
            }
        }
}

void display_poll() {
    const bool resize = layout_show_status != settings.show_status;
    if (resize) display_page_size();
    if (dashboard_revision != dashboard_layout_revision()) reload_dashboard_pages();
    else if (resize) refit_dashboard_pages();
    static std::string previous_enabled;
    if (previous_enabled != settings.enabled_dashboard_pages) {
        previous_enabled = settings.enabled_dashboard_pages;
        std::lock_guard<std::mutex> guard(pages_mutex);
        for (auto &p : display_pages) p.enabled = page_enabled(p);
    }
    if (!in_menu) display_change_page(0);
#ifdef __linux__
    if (!host_options.render_display) {
        // Data expiry and history gaps still matter without an LCD renderer.
        data_timeout();
        return;
    }
#endif
    if (!display_on)
        return;

    uint64_t t0 = esp_timer_get_time();
    if (!hardware_is_rgb()) {
        static uint64_t last_render;
        if (t0 - last_render < 100000ULL)
            return;
        last_render = t0;
    }
    read_analog_pins();

    //printf("draw clear %d\n", display_on);
    uint64_t t1 = esp_timer_get_time();

    draw_clear(true);
    draw_color(TEXT_COLOR);

#if 0
    draw_color(GAUGE_RING_COLOR);
//    draw_box(40, 40, 30, 30);
        int ht = 14;
        draw_set_font(ht);
	draw_text(0, 0, "OVER TEMPERATURE");


    draw_color(GAUGE_DIAL_COLOR);
    static int ri=100;
    ri++;
    draw_circle(DRAW_LCD_H_RES/3, DRAW_LCD_V_RES/2, ri, 6 );
    draw_thick_line(10, 10,100, 30, 10);
    if(ri>80)
        ri = 40;
    static float r;
    r+=.1;
    float s=sin(r), c = cos(r);
    draw_color(ACCENT_COLOR);
    int x0 = DRAW_LCD_H_RES/4;
    int tw = DRAW_LCD_H_RES/80;
    draw_triangle(x0+c*tw, x0+s*tw-c*tw, x0-c*tw, x0-s*tw-c*tw, x0-s*x0/2, x0+c*x0/2);

    draw_send_buffer();
    return;
#endif
    
    static uint64_t safetemp_time;
    if(over_temperature) { // above 75C is an issue...
        int ht = 14;
        draw_set_font(ht);
        draw_text(0, 0, "OVER TEMPERATURE");
        draw_send_buffer();
#ifdef __linux__
        linux_frame_complete();
#endif
        buzzer_buzz(700, 200, 3);

        if(t0 - safetemp_time > 30000000ULL) { // after 30 seconds sleep
            // hopefully safer in deep sleep
            /*
            ledcDetach(14);
            pinMode(14, OUTPUT);  // strap for display
            digitalWrite(14, 0);
            */
            esp_deep_sleep_start();
        }
        return;
    }
    safetemp_time = t0;
    
    if (force_wifi_ap_mode) {
        int ht = 14;
        draw_set_font(ht);
        draw_text(0, 0, "WIFI AP");

        draw_text(0, 20, "pypilot_mfd");
        draw_text(0, 60, "http://pypilot_mfd.local");

        char buf[16];
        snprintf(buf, sizeof buf, "Version %.2f", VERSION);
        draw_text(0, 100, buf);

        draw_send_buffer();
#ifdef __linux__
        linux_frame_complete();
#endif
        return;
    }

    data_timeout();
    uint64_t t2 = esp_timer_get_time();

    if (in_menu)
        menu_render();
    else if (settings.cur_page >= 0)
        pages[cur_page()]->render();
    else {
        const std::string message = "No dashboard pages enabled";
        int font = hardware_is_rgb() ? 30 : 13;
        while (draw_set_font(font) && draw_text_width(message) > page_width-4 && font>8) --font;
        draw_text(std::max(0,(page_width-draw_text_width(message))/2), (page_height-font)/2, message);
    }

    if (settings.show_status)
        render_status();

    uint64_t t3 = esp_timer_get_time();

    draw_send_buffer();
#ifdef __linux__
    linux_frame_complete();
#endif
    uint64_t t4 = esp_timer_get_time();
    ESP_LOGI(TAG, "render took %llu %llu %llu %llu\n", t1-t0, t2-t1, t3-t2, t4-t3);
}
