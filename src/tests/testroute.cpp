/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#include <cassert>
#include <iostream>
#include "../main/route_nmea.cpp"
route_info_t route_info;
static int64_t clock_us=1000000;
extern "C" int64_t esp_timer_get_time() { return clock_us; }
float convert_decimal_ll(float value) {float degrees=std::floor(value/100);return degrees+(value-degrees*100)/60;}
int main() {
    auto parse=[](const char *line){return route_parse_nmea(line,USB_NMEA_DATA);};
    assert(parse("$GPRMB,A,0.20,L,START,DEST,3749.2000,N,12221.6000,W,2.4,160.0,4.5,V*00")==route_parse_result::updated);
    assert(std::abs(route_info.wpt_lat-37.82)<.00002 && std::abs(route_info.wpt_lon+122.36)<.00002);
    assert(route_info.xte==-.2f && route_info.brg==160 && route_info.target_bearing==160);
    assert(parse("$GPAPB,A,A,0.10,R,N,V,V,157.0,T,DEST,160.0,T,158.0,T*00")==route_parse_result::updated);
    assert(route_info.target_bearing==158 && route_info.brg==160 && route_info.to_wpt=="DEST");
    assert(parse("$GPRMB,A,0.20,L,,DEST,3749.2000,N,12221.6000,W,2.4,162.0,4.5,V,A*00")==route_parse_result::updated);
    assert(route_info.target_bearing==158 && route_info.brg==162 && route_info.from_wpt.empty());
    clock_us+=6000000;
    assert(parse("$GPRMB,A,0.20,L,,DEST,3749.2000,N,12221.6000,W,2.4,162.0,4.5,V*00")==route_parse_result::updated);
    assert(route_info.target_bearing==162);
    for(const char *bad:{"$GPAPB,A,A,", "$GPAPB,A,A,0.1,R,N,V,V,150,T,DEST,160,T",
        "$GPRMB,A,0.2,L,A,B,3799.0,N,12221.6,W,1,160,2,V*00",
        "$GPAPB,A,A,0.1,R,N,V,V,150,M,DEST,160,M,158,M*00"})
        assert(parse(bad)==route_parse_result::invalid);
    assert(route_info.target_bearing==162 && route_info.wpt_lat>37 && route_info.wpt_lat<38);
    assert(parse("$GPRMB,V,0.2,L,A,B,3749.2,N,12221.6,W,1,160,2,V*00")==route_parse_result::ignored);
    assert(parse("$GPAPB,A,A,0.10,R,N,V,V,157.0,T,NEW,160.0,T,158.0,T*00")==route_parse_result::updated);
    assert(std::isnan(route_info.wpt_lat) && std::isnan(route_info.wpt_lon));
    std::cout<<"PASS route NMEA: waypoint coordinates, bearing/steering fields, APB priority, empty IDs and malformed/invalid reports\n";
}
