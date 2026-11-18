/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#include <cassert>
#include <iostream>
#include <rapidjson/document.h>
#include "../main/ais.cpp"
#include "../main/web_dashboard_ais.cpp"

static int64_t clock_us = 1000000000;
extern "C" int64_t esp_timer_get_time() { return clock_us; }
static std::map<display_item_e,float> own_values;
void display_data_update(display_item_e item, float value, data_source_e) { own_values[item]=value; }
bool display_data_get(display_item_e item, float &value) {
    auto i=own_values.find(item); if (i==own_values.end()) return false;
    value=i->second; return std::isfinite(value);
}
float deg2rad(float degrees) { return degrees * float(std::acos(-1.0)/180); }
float resolv(float degrees, float mid) { return std::remainder(degrees-mid,360.f)+mid; }
static ship target(int id, float x, float y, float speed, float course) {
    ship s; s.mmsi=id; s.name="Target "+std::to_string(id); s.timestamp=clock_us;
    s.lat=y/60; s.lon=x/60; s.sog=speed; s.cog=course; return s;
}
static void near(float actual, float expected, float tolerance=.02f) {
    assert(std::isfinite(actual) && std::abs(actual-expected)<tolerance);
}
int main() {
    ship s=target(1,0,1,10,180);
    s.compute(0,0,0,NAN,clock_us); near(s.tcpa,360); near(s.cpa,0); near(s.dist,1);
    assert(s.approaching(2) && !s.approaching(.5));
    s.cog=0; s.compute(0,0,0,NAN,clock_us); near(s.tcpa,-360); assert(!s.approaching(2));
    s.compute(0,0,10,0,clock_us); assert(std::isnan(s.tcpa) && !s.approaching(2));
    s.sog=0; s.cog=NAN; s.compute(0,0,10,0,clock_us); near(s.tcpa,360); near(s.cpa,0);
    s=target(2,1,1,10,270); s.compute(0,0,10,0,clock_us); near(s.tcpa,360); near(s.cpa,0);
    s=target(1,0,1,10,180); s.compute(0,0,0,NAN,clock_us+36000000); near(s.dist,.9); near(s.tcpa,324);
    s.compute(0,0,NAN,NAN,clock_us); assert(std::isfinite(s.dist) && std::isnan(s.tcpa));
    s.compute(NAN,0,0,0,clock_us); assert(std::isnan(s.dist) && std::isnan(s.tcpa));
    assert(s.fresh(clock_us) && !s.fresh(clock_us+601000000));
    ship empty; assert(!empty.fresh(clock_us));
    std::cout << "PASS AIS CPA/TCPA: closing, receding, parallel, anchored, crossing, report age and unknown GPS\n";

    own_values={{LATITUDE,0},{LONGITUDE,0},{GPS_SPEED,0}};
    ships={{1,target(1,0,1,10,180)},{2,target(2,0,2,10,0)}};
    dashboard_ais_client client;
    auto snapshot=dashboard_ais_collect(clock_us);
    auto message=dashboard_ais_update(client,snapshot);
    rapidjson::Document d; d.Parse(message.c_str());
    assert(!d.HasParseError() && d["reset"].GetBool() && d["targets"].Size()==2);
    assert(d["targets"][0]["tcpa"].GetDouble()>0 && d["targets"][1]["tcpa"].GetDouble()<0);
    assert(dashboard_ais_update(client,snapshot).empty());
    ships.erase(2); snapshot=dashboard_ais_collect(clock_us);
    message=dashboard_ais_update(client,snapshot); d.Parse(message.c_str());
    assert(!d.HasMember("reset") && d["removed"].Size()==1 && d["removed"][0].GetInt()==2);
    snapshot=dashboard_ais_collect(clock_us+601000000);
    message=dashboard_ais_update(client,snapshot); d.Parse(message.c_str());
    assert(d["targets"].Empty() && d["removed"].Size()==1);
    ships.clear();
    for(int i=100;i>0;--i) ships[i]=target(i,i*.05f,0,0,NAN);
    snapshot=dashboard_ais_collect(clock_us);
    assert(snapshot.targets.size()==64 && snapshot.total==100 && snapshot.targets.count(64) && !snapshot.targets.count(65));
    message=dashboard_ais_update(client,snapshot); d.Parse(message.c_str());
    assert(d["truncated"].GetBool() && d["total"].GetInt()==100);
    ships[101]=target(101,0,6,10,180);
    snapshot=dashboard_ais_collect(clock_us);
    assert(snapshot.targets.size()==64 && snapshot.total==101 && snapshot.targets.count(101));
    dashboard_ais_update(client,snapshot);
    own_values.erase(LATITUDE);
    snapshot=dashboard_ais_collect(clock_us);
    message=dashboard_ais_update(client,snapshot); d.Parse(message.c_str());
    assert(d["own"]["lat"].IsNull() && d["targets"].Empty() && d["removed"].Size()==64);
    std::cout << "PASS AIS stream: snapshot, unchanged suppression, removals, stale expiry, bounded targets preserving future CPA and missing position\n";
}
