/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#include "display_fields.h"
#include "display.h"
#include "pypilot_client.h"
#include "utils.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstdio>

const pypilot_display_field pypilot_display_fields[] = {
    {"pypilot_heading", "heading", "ap.heading", 0, true, false},
    {"pypilot_command", "command", "ap.heading_command", 0, true, true},
    {"pypilot_mode", "mode", "ap.mode", 1, false, false},
    {"pypilot_profile", "profile", "profile", 1, false, false},
    {"pypilot_runtime", "runtime", "ap.runtime", 1, false, false},
    {"pypilot_watts", "watts", "servo.watts", 1, false, false},
    {"pypilot_amp_hours", "amp hours", "servo.amp_hours", 1, false, false},
    {"pypilot_rudder", "rudder", "rudder.angle", 1, false, false},
    {"pypilot_voltage", "voltage", "servo.voltage", 1, false, false},
    {"pypilot_motor_temp", "motor T", "servo.motor_temp", 1, false, false},
    {"pypilot_controller_temp", "controller T", "servo.controller_temp", 1, false, false}
};
const size_t pypilot_display_field_count = sizeof pypilot_display_fields / sizeof *pypilot_display_fields;
const pypilot_display_field *display_pypilot_field(const std::string &id)
{
    for (const auto &field : pypilot_display_fields) if (id == field.id) return &field;
    return nullptr;
}

const route_display_values &display_route_values()
{
    float speed=NAN, course=NAN, latitude=NAN, longitude=NAN;
    display_data_get(GPS_SPEED,speed); display_data_get(GPS_HEADING,course);
    display_data_get(LATITUDE,latitude); display_data_get(LONGITUDE,longitude);
    const std::array<float,7> inputs={route_info.target_bearing,speed,course,latitude,longitude,
                                    route_info.wpt_lat,route_info.wpt_lon};
    static std::array<float,7> previous;
    static bool initialized=false;
    static route_display_values value{NAN,"---","---"};
    if (initialized && std::equal(inputs.begin(),inputs.end(),previous.begin(),
        [](float a,float b) { return a==b || (std::isnan(a) && std::isnan(b)); })) return value;
    previous=inputs; initialized=true;
    value.vmg=speed*cosf(deg2rad(route_info.target_bearing-course));
    float bearing,range;
    distance_bearing(latitude,longitude,route_info.wpt_lat,route_info.wpt_lon,&range,&bearing);
    float projected=range*cosf(deg2rad(bearing-course));
    value.range=std::isfinite(range)&&std::isfinite(projected) ?
        float_to_str(range,2)+"/"+float_to_str(projected,2) : "---";
    if (value.vmg>0 && std::isfinite(range)) {
        float hours,minutes=60*modff(range/value.vmg,&hours);
        float seconds=60*modff(minutes,&minutes);
        value.ttg=float_to_str(hours,0)+":"+float_to_str(minutes,0)+":"+float_to_str(seconds,0);
    } else value.ttg="---";
    return value;
}

std::string display_time_text(float value)
{
    if (!std::isfinite(value)) return "---";
    float hours,minutes;
    float seconds=modff(value/60,&minutes)*60;
    minutes=modff(minutes/60,&hours)*60;
    char buffer[24];
    snprintf(buffer,sizeof buffer,"%02d:%02d:%02d",int(hours),int(minutes),int(seconds));
    return buffer;
}

std::string display_position_text(float value, bool latitude, std::string &units)
{
    if (!std::isfinite(value)) { units.clear();return "---"; }
    units=std::string("°")+(latitude?(value<0?"S":"N"):(value<0?"W":"E"));
    value=std::abs(value);
    if (settings.lat_lon_format=="degrees") return float_to_str(value,6);
    float whole,part=modff(value,&whole)*60;
    std::string text=float_to_str(whole,0)+",";
    if (settings.lat_lon_format=="seconds") {
        part=modff(part,&whole)*60;
        return text+float_to_str(whole,0)+","+float_to_str(part,2);
    }
    return text+float_to_str(part,4);
}

bool display_field_value(const std::string &id, float &value, std::string &text, std::string *units)
{
    value=NAN;
    if (units) units->clear();
    if (id=="time") {
        display_data_get(TIME,value);text=display_time_text(value);return true;
    }
    if (id=="latitude" || id=="longitude") {
        display_data_get(id=="latitude"?LATITUDE:LONGITUDE,value);
        std::string suffix; text=display_position_text(value,id=="latitude",suffix);
        if (units) *units=suffix;
        return true;
    }
    if (auto *field=display_pypilot_field(id)) {
        pypilot_client_strobe();
        text=field->command && pypilot_client_value("ap.enabled")=="false" ? "standby" :
             pypilot_client_value(field->key,field->digits);
        char *end=nullptr; float number=strtof(text.c_str(),&end);
        if (end!=text.c_str() && !*end && std::isfinite(number)) value=number;
        return true;
    }
    if (id=="route_xte") { value=route_info.xte; text=float_to_str(value,1); }
    else if (id=="route_bearing") { value=route_info.brg; text=float_to_str(value,0); }
    else if (id=="route_course") { value=route_info.target_bearing; text=float_to_str(value,0); }
    else if (id=="route_vmg") { value=display_route_values().vmg; text=std::isfinite(value)?float_to_str(value,0):"---"; }
    else if (id=="route_range") text=display_route_values().range;
    else if (id=="route_ttg") text=display_route_values().ttg;
    else return false;
    return true;
}
