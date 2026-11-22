/*  Copyright (C) 2026 Sean D'Epagnier
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.  
*/

function on_display_settings() {
    post(['use_360', 'use_fahrenheit', 'use_inHg', 'use_depth_ft',
          'lat_lon_format', 'backlight', 'mirror', 'power_button',
          ...(gei('color_scheme_row').hidden ? ['invert', 'contrast'] : ['color_scheme'])]);
}

function update_display_hardware(msg) {
    if (!('lcd_rgb' in msg) || !gei('contrast_row')) return;
    gei('contrast_row').hidden = msg.lcd_rgb;
    gei('invert_row').hidden = msg.lcd_rgb;
    gei('color_scheme_row').hidden = !msg.lcd_rgb;
}

// The checkboxes are presentation only: zero is the saved off value.
const alarmThresholds = {
    anchor_alarm: ['anchor_alarm_distance', 10],
    course_alarm: ['course_alarm_error', 5],
    weather_alarm_pressure: ['weather_alarm_min_pressure', 980],
    weather_alarm_pressure_rate: ['weather_alarm_pressure_rate_value', 10],
    weather_alarm_lightning: ['weather_alarm_lightning_distance', 10],
    depth_alarm: ['depth_alarm_min', 5],
    depth_alarm_rate: ['depth_alarm_rate_value', 1]
};

function update_alarm_settings(msg) {
    for (const [toggle, [threshold, initial]] of Object.entries(alarmThresholds)) {
        if (!(threshold in msg) || !gei(toggle)) continue;
        const enabled = Number(msg[threshold]) > 0;
        setElementValue(toggle, enabled);
        if (!enabled) gei(threshold).value = initial;
    }
}

function on_alarm_settings() {
    const values = fields(['course_alarm_course', 'gps_speed_alarm', 'gps_min_speed_alarm_knots',
        'gps_max_speed_alarm_knots', 'wind_speed_alarm', 'wind_min_speed_alarm_knots',
        'wind_max_speed_alarm_knots', 'water_speed_alarm', 'water_min_speed_alarm_knots',
        'water_max_speed_alarm_knots', 'ais_alarm', 'ais_alarm_cpa', 'ais_alarm_tcpa',
        'pypilot_alarm_noconnection', 'pypilot_alarm_fault', 'pypilot_alarm_no_imu',
        'pypilot_alarm_no_motor_controller', 'pypilot_alarm_lost_mode']);
    for (const [toggle, [threshold]] of Object.entries(alarmThresholds))
        values[threshold] = gei(toggle).checked ? Number(gei(threshold).value) : 0;
    websocket.send(JSON.stringify(values));
}
