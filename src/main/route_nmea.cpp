/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#include "route_nmea.h"
#include "display.h"
#include <esp_timer.h>
#include <array>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <string_view>

float convert_decimal_ll(float value);
namespace {
struct fields {
    std::array<std::string_view,20> values;
    unsigned count=0;
    explicit fields(const char *p) {
        if (*p==',') ++p;
        while (count<values.size()) {
            const char *end=p;
            while (*end && *end!=',' && *end!='*') ++end;
            values[count++]={p,size_t(end-p)};
            if (*end!=',') break;
            p=end+1;
        }
    }
    bool number(unsigned index,float &value) const {
        if(index>=count || values[index].empty() || values[index].size()>=32) return false;
        char text[32];std::memcpy(text,values[index].data(),values[index].size());text[values[index].size()]=0;
        char *end;value=std::strtof(text,&end);
        return end==text+values[index].size() && std::isfinite(value);
    }
    std::string text(unsigned index) const { return std::string(values[index].substr(0,31)); }
};
bool coordinate(const fields &f,unsigned index,bool latitude,float &value) {
    float raw;
    if(!f.number(index,raw) || raw<0 || std::fmod(raw,100.f)>=60) return false;
    auto hemisphere=f.values[index+1];
    if(latitude ? hemisphere!="N" && hemisphere!="S" : hemisphere!="E" && hemisphere!="W") return false;
    value=convert_decimal_ll(raw);
    if (value>(latitude?90:180)) return false;
    if(hemisphere=="S" || hemisphere=="W") value=-value;
    return true;
}
bool apb_valid=false;
uint64_t apb_time;
data_source_e apb_source;
}

route_parse_result route_parse_nmea(const char *line,data_source_e source)
{
    if(std::strlen(line)<7) return route_parse_result::invalid;
    fields f(line+6);
    // Field definitions: https://gpsd.io/NMEA.html (RMB and APB).
    if(!std::strncmp(line+3,"RMB",3)) {
        if(!f.count || f.values[0]!="A") return route_parse_result::ignored;
        float xte,lat,lon,bearing;
        if(f.count<13 || !f.number(1,xte) || xte<0 ||
           (f.values[2]!="L" && f.values[2]!="R") ||
           !coordinate(f,5,true,lat) || !coordinate(f,7,false,lon) ||
           !f.number(10,bearing) || bearing<0 || bearing>360) return route_parse_result::invalid;
        route_info.xte=f.values[2]=="L"?-xte:xte;
        route_info.from_wpt=f.text(3);route_info.to_wpt=f.text(4);
        route_info.wpt_lat=lat;route_info.wpt_lon=lon;route_info.brg=bearing;
        const uint64_t now=esp_timer_get_time();
        if(!apb_valid || source!=apb_source || now-apb_time>=5000000)
            route_info.target_bearing=bearing;
        return route_parse_result::updated;
    }
    if(!std::strncmp(line+3,"APB",3)) {
        if(f.count<2) return route_parse_result::invalid;
        if(f.values[0]!="A" || f.values[1]!="A") return route_parse_result::ignored;
        float xte,bearing,steer;
        if(f.count<14 || f.values[4]!="N" || f.values[11]!="T" || f.values[13]!="T" ||
           (f.values[3]!="L" && f.values[3]!="R") || !f.number(2,xte) || xte<0 ||
           !f.number(10,bearing) || bearing<0 || bearing>360 ||
           !f.number(12,steer) || steer<0 || steer>360) return route_parse_result::invalid;
        route_info.xte=f.values[3]=="L"?-xte:xte;
        const auto destination=f.text(9);
        if (route_info.to_wpt!=destination) route_info.wpt_lat=route_info.wpt_lon=NAN;
        route_info.to_wpt=destination;route_info.brg=bearing;route_info.target_bearing=steer;
        apb_valid=true;apb_time=esp_timer_get_time();apb_source=source;
        return route_parse_result::updated;
    }
    return route_parse_result::invalid;
}
