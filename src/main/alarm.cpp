/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include <string>
#include <math.h>
#include <esp_timer.h>

#include "alarm.h"
#include "settings.h"
#include "display.h"
#include "ais.h"
#include "pypilot_client.h"
#include "utils.h"
#include "menu.h"
#include "buzzer.h"

std::string alarm_name(alarm_e alarm)
{
    switch(alarm) {
    case ANCHOR_ALARM: return "Anchor Alarm";
    case COURSE_ALARM: return "Course Alarm";
    case GPS_SPEED_ALARM: return "GPS Speed Alarm";
    case WIND_SPEED_ALARM: return "Wind Speed Alarm";
    case WATER_SPEED_ALARM: return "Water Speed Alarm";
    case WEATHER_ALARM: return "Weather Alarm";
    case DEPTH_ALARM: return "Depth Alarm";
    case PYPILOT_ALARM: return "pypilot Alarm";
    default: break;
    }
    return "";
}

static uint64_t last_alarm_trigger[ALARM_COUNT];
static std::string alarm_reason[ALARM_COUNT];
static void trigger(alarm_e alarm, std::string reason="")
{
    uint64_t t = esp_timer_get_time();
    if(t - last_alarm_trigger[alarm] < 5000000ULL)
        return;


    buzzer_buzz(reason.length() ? 4000 : 2000, 1000, alarm % 4);
    last_alarm_trigger[alarm] = t;
    alarm_reason[alarm] = reason.length() ? reason : "no data";

    menu_switch_alarm(alarm);
    display_toggle(true);
}

uint32_t alarm_last(alarm_e alarm, std::string &reason)
{
    uint64_t lt = last_alarm_trigger[alarm];
    if(!lt)
        return 0;
    reason = alarm_reason[alarm];
    return (esp_timer_get_time() - lt) / 1000;
}

float alarm_anchor_dist;
    
void alarm_anchor_reset() {
    std::string source;
    uint64_t time;
    if(!display_data_get(LATITUDE, settings.anchor_lat, source, time))
        printf("Failed to get anchor");
    if(!display_data_get(LONGITUDE, settings.anchor_lon, source, time))
        printf("Failed to get anchor");
}

static void alarm_poll_anchor()
{
    if(settings.anchor_alarm_distance == 0) { // off
        alarm_anchor_dist = NAN;
        return;
    }

    float lat, lon;
    if(!display_data_get(LATITUDE, lat)||!display_data_get(LONGITUDE, lon)) {
        alarm_anchor_dist = NAN;
        printf("Failed to get lat/lon when anchor alarm set\n");
        trigger(ANCHOR_ALARM, "no gps fix");
        return;
    }

    distance_bearing(lat, lon, settings.anchor_lat, settings.anchor_lon, &alarm_anchor_dist, 0);
    alarm_anchor_dist *= 1852; // convert NMi to meters

    if(alarm_anchor_dist > settings.anchor_alarm_distance)
        trigger(ANCHOR_ALARM, "radius");
}

float alarm_course_error;

static void alarm_poll_course()
{
    if(settings.course_alarm_error == 0) {
        alarm_course_error = NAN;
        return;
    }

    float heading;
    if(!display_data_get(GPS_HEADING, heading)) {
        alarm_course_error = NAN;
        trigger(COURSE_ALARM, "no gps heading");
        return;
    }

    alarm_course_error = fabsf(resolv(heading - settings.course_alarm_course));
    if(alarm_course_error > settings.course_alarm_error)
        trigger(COURSE_ALARM, "course");
}    

static void alarm_poll_speed(bool enabled, int min_speed_limit, int max_speed_limit, display_item_e item, alarm_e alarm)
{
    if(!enabled)
        return;

    float speed;
    if(!display_data_get(item, speed))
        trigger(alarm);

    if(speed < min_speed_limit)
        trigger(alarm, "min speed");
    else if(speed > max_speed_limit)
        trigger(alarm, "max speed");
}

struct falling_rate {
    float previous = NAN, rate = 0;
    uint64_t time = 0;
    void reset() { previous = NAN; rate = 0; time = 0; }
    float update(float value, uint64_t t, float max_gap) {
        if (t == time) return rate; // The same sample is not another measurement.
        float dt = (t - time) / 1e6f;
        if (!std::isfinite(previous) || t < time || dt > max_gap)
            rate = 0;
        else
            rate = .1f * (previous-value) / dt * 60 + .9f * rate;
        previous = value; time = t;
        return rate;
    }
};

static void alarm_poll_weather()
{
    static falling_rate pressure_rate;
    if (settings.weather_alarm_min_pressure || settings.weather_alarm_pressure_rate_value) {
        float pressure;
        std::string source;
        uint64_t time;
        if (!display_data_get(BAROMETRIC_PRESSURE, pressure, source, time)) {
            pressure_rate.reset();
            trigger(WEATHER_ALARM);
        } else {
            pressure *= 1000; // Stored as bar; both thresholds use mbar.
            if (settings.weather_alarm_min_pressure && pressure < settings.weather_alarm_min_pressure)
                trigger(WEATHER_ALARM, "pressure");
            if (settings.weather_alarm_pressure_rate_value) {
                if (pressure_rate.update(pressure, time, 50) > settings.weather_alarm_pressure_rate_value)
                    trigger(WEATHER_ALARM, "pressure rate");
            } else pressure_rate.reset();
        }
    } else pressure_rate.reset();

    if (settings.weather_alarm_lightning_distance && lightning_distance &&
        lightning_distance < settings.weather_alarm_lightning_distance) {
        trigger(WEATHER_ALARM, "lightning");
        lightning_distance = 0;
    }
}

static void alarm_poll_depth()
{
    static falling_rate depth_rate;
    if (!settings.depth_alarm_min && !settings.depth_alarm_rate_value) {
        depth_rate.reset();
        return;
    }
    float depth;
    std::string source;
    uint64_t time;
    if (!display_data_get(DEPTH, depth, source, time)) {
        depth_rate.reset();
        trigger(DEPTH_ALARM);
        return;
    }
    if (settings.depth_alarm_min && depth < settings.depth_alarm_min)
        trigger(DEPTH_ALARM, "min depth");
    if (settings.depth_alarm_rate_value) {
        if (depth_rate.update(depth, time, 10) > settings.depth_alarm_rate_value)
            trigger(DEPTH_ALARM, "depth rate");
    } else depth_rate.reset();
}

float alarm_ship_tcpa;
static void alarm_poll_ais()
{
    if(!settings.ais_alarm)
        return;

    uint64_t t = esp_timer_get_time();
    alarm_ship_tcpa = INFINITY;
    for(std::map<int, ship>::iterator it = ships.begin(); it != ships.end(); it++) {
        ship &s = it->second;

        if(t-s.timestamp > 5*60*1000000ULL) // out of date
            return;

        if(s.tcpa < alarm_ship_tcpa)
            alarm_ship_tcpa = s.tcpa;
        if(s.cpa < settings.ais_alarm_cpa && s.tcpa < settings.ais_alarm_tcpa*60)
            trigger(AIS_ALARM, "SHIPS!");
    }
}

static void alarm_poll_pypilot()
{
    float pypilot;
    if(settings.pypilot_alarm_noconnection) {
        if(!display_data_get(PYPILOT, pypilot))
            trigger(PYPILOT_ALARM);
        pypilot_client_strobe();
    }

    if(settings.pypilot_alarm_fault) {
        std::string x = pypilot_client_value("servo.flags");
        if(endsWith(x, "FAULT"))
            trigger(PYPILOT_ALARM, x);
        pypilot_client_strobe();
    }

    if(settings.pypilot_alarm_no_imu) {
        if(pypilot_client_value("imu.frequency", 0) == "0")
            trigger(PYPILOT_ALARM, "no imu");
        pypilot_client_strobe();
    }

    if(settings.pypilot_alarm_no_motor_controller) {
        if(pypilot_client_value("servo.controller") == "none")
            trigger(PYPILOT_ALARM, "no motor contr");
        pypilot_client_strobe();
    }

    if(settings.pypilot_alarm_lost_mode) {
        if(pypilot_client_value("ap.lostmode") == "true")
            trigger(PYPILOT_ALARM, "lost mode"); 
        pypilot_client_strobe();
    }
}

void alarm_poll()
{
    alarm_poll_anchor();
    alarm_poll_course();
    alarm_poll_speed(settings.gps_speed_alarm, settings.gps_min_speed_alarm_knots,
                     settings.gps_max_speed_alarm_knots, GPS_SPEED, GPS_SPEED_ALARM);
    alarm_poll_speed(settings.wind_speed_alarm, settings.wind_min_speed_alarm_knots,
                     settings.wind_max_speed_alarm_knots, WIND_SPEED, WIND_SPEED_ALARM);
    alarm_poll_speed(settings.water_speed_alarm, settings.water_min_speed_alarm_knots,
                     settings.water_max_speed_alarm_knots, WATER_SPEED, WATER_SPEED_ALARM);
    alarm_poll_weather();
    alarm_poll_depth();
    alarm_poll_ais();
    alarm_poll_pypilot();
}

void alarm_setup()
{
    // configure pypilot watches for alarms
    pypilot_watch("servo.flags"); // for faults
    pypilot_watch("imu.frequency"); // for lost imu
    pypilot_watch("servo.controller"); // for lost controller
    pypilot_watch("ap.lostmode"); // for lost mode
}
