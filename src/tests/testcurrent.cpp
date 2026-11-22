/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#include "current_vector.h"
#include <cassert>
#include <cstdio>

static void check(current_vector value,float starboard,float forward)
{
    assert(std::abs(value.starboard-starboard)<.0001f);
    assert(std::abs(value.forward-forward)<.0001f);
    assert(std::abs(value.speed-std::hypot(starboard,forward))<.0001f);
}
int main()
{
    check(calculate_current(5,0,5,0,0),0,0);
    check(calculate_current(6,0,5,0,0),0,1);
    check(calculate_current(4,0,5,0,0),0,-1);
    const float course=std::atan2(1.f,5.f)*180/3.14159265358979323846f;
    check(calculate_current(std::sqrt(26.f),course,5,0,0),1,0);
    check(calculate_current(std::sqrt(26.f),-course,5,0,0),-1,0);
    check(calculate_current(std::sqrt(26.f),90+course,5,90,0),1,0);
    check(calculate_current(5,20,5,10,10),0,0);
    check(calculate_current(5,350,5,0,-10),0,0);
    check(calculate_current(5,1,5,359,2),0,0);
    check(calculate_current(0,NAN,0,0,NAN),0,0);
    check(calculate_current(0,NAN,2,90,0),0,-2);
    check(calculate_current(2,90,0,0,NAN),2,0);
    assert(std::isnan(calculate_current(5,0,5,0,NAN).speed));
    assert(std::isnan(calculate_current(5,NAN,5,0,0).speed));
    assert(std::isnan(calculate_current(5,0,5,NAN,0).speed));
    assert(std::isnan(calculate_current(-1,0,5,0,0).speed));
    assert(std::isnan(calculate_current(5,0,-1,0,0).speed));
    assert(std::isnan(calculate_current(5,0,5,0,181).speed));
    puts("PASS current vector: following/opposing/cross currents, boat reference, signed leeway, north wrap, zero and missing data");
}
