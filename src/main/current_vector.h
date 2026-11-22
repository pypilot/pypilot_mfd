/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#pragma once
#include <cmath>

struct current_vector {
    // Knots in the boat's frame: positive starboard and forward. The vector
    // points toward the direction of current flow, not where it comes from.
    float starboard=NAN,forward=NAN,speed=NAN;
};

inline current_vector calculate_current(float sog,float cog,float stw,float heading,float leeway)
{
    if(!std::isfinite(sog) || !std::isfinite(stw) || sog<0 || stw<0 || !std::isfinite(heading) ||
       (sog>0 && !std::isfinite(cog)) ||
       (stw>0 && (!std::isfinite(leeway) || std::abs(leeway)>180)))return {};
    constexpr float radians=3.14159265358979323846f/180;
    const float ground_angle=(cog-heading)*radians,water_angle=leeway*radians;
    const float x=(sog>0?sog*std::sin(ground_angle):0)-(stw>0?stw*std::sin(water_angle):0);
    const float y=(sog>0?sog*std::cos(ground_angle):0)-(stw>0?stw*std::cos(water_angle):0);
    return {x,y,std::hypot(x,y)};
}
