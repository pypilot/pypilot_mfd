/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sys/stat.h>
#include <unistd.h>
#include <rapidjson/document.h>
#include <rapidjson/prettywriter.h>
#include <rapidjson/stringbuffer.h>
#include "settings.h"
#include "hardware.h"

unsigned error_count;
void sensors_write_transmitters(rapidjson::PrettyWriter<rapidjson::StringBuffer> &writer, bool)
{
    writer.StartObject();
    writer.EndObject();
}
void sensors_read_transmitters(const rapidjson::Value &) {}

static void obsolete_alarm_files_check()
{
    const auto contents=[](const char *path) {
        std::ifstream file(path);return std::string(std::istreambuf_iterator<char>(file),{});
    };
    const auto write=[](const char *path,const rapidjson::Document &doc) {
        rapidjson::StringBuffer json;rapidjson::PrettyWriter<rapidjson::StringBuffer> writer(json);
        doc.Accept(writer);std::ofstream file(path);file<<json.GetString();assert(file.good());
    };
    settings.wifi_channel=6;settings_store();settings_load();
    const auto current=contents("settings.json"),backup=contents("settings.json.bak");
    struct obsolete { const char *flag,*threshold; int value; };
    for(const auto &entry : {obsolete{"anchor_alarm","anchor_alarm_distance",30},
         {"course_alarm","course_alarm_error",15},
         {"weather_alarm_pressure","weather_alarm_min_pressure",980},
         {"weather_alarm_pressure_rate","weather_alarm_pressure_rate_value",4},
         {"weather_alarm_lightning","weather_alarm_lightning_distance",10},
         {"depth_alarm","depth_alarm_min",6},{"depth_alarm_rate","depth_alarm_rate_value",3}}) {
        for(bool enabled:{false,true}) {
            rapidjson::Document old;old.Parse(current.c_str());
            rapidjson::Value flag(entry.flag,old.GetAllocator());
            old.AddMember(flag,enabled,old.GetAllocator());
            old[entry.threshold].SetInt(entry.value);old["wifi_channel"].SetInt(11);
            write("settings.json",old);settings.wifi_channel=1;settings_load();
            assert(settings.wifi_channel==6); // Entire obsolete file rejected; valid backup used.
            assert(settings.anchor_alarm_distance==0 && settings.course_alarm_error==0 &&
                   settings.weather_alarm_min_pressure==0 && settings.weather_alarm_pressure_rate_value==0 &&
                   settings.weather_alarm_lightning_distance==0 && settings.depth_alarm_min==0 && settings.depth_alarm_rate_value==0);
            assert(contents("settings.json.bak")==backup);
        }
    }
    // Neither an obsolete primary nor an obsolete backup is migrated/applied.
    const auto old=contents("settings.json");
    {std::ofstream file("settings.json.bak");file<<old;}
    settings.wifi_channel=1;settings_load();
    assert(settings.wifi_channel==DEF_WIFI_CHANNEL && settings.depth_alarm_rate_value==0);
    rapidjson::Document reset;reset.Parse(contents("settings.json").c_str());
    assert(!reset.HasParseError() && !reset.HasMember("depth_alarm_rate"));
    // Current files still load normally, with no format-marker change.
    {std::ofstream file("settings.json");file<<current;}
    settings_load();assert(settings.wifi_channel==6);
    puts("PASS obsolete alarm files rejected; valid backup/default fallback; current settings preserved");
}

int main()
{
    char directory[] = "/tmp/pypilot-settings-test.XXXXXX";
    assert(mkdtemp(directory));
    assert(chdir(directory) == 0);
    // Filesystem tests stay in an isolated directory, never the user's settings.
    settings_load();
    assert(settings.wifi_channel == DEF_WIFI_CHANNEL);
    assert(settings.output_signalk_sources == 1);
    assert(settings.output_nmea_pypilot_sources == 1);
    assert(settings.output_nmea_signalk_sources == 1);
    assert(settings.output_nmea_tcp_client_sources == 1);
    assert(settings.output_nmea_tcp_server_sources == 1);
    assert(settings_set_value("output_signalk_sources", "wireless, usb_host"));
    assert(!settings_set_value("output_signalk_sources", "pypilot"));
    assert(!settings_set_value("output_signalk_sources", "nmea_pypilot"));
    assert(!settings_set_value("output_usb_sources", "usb_device"));
    assert(!settings_set_value("output_usb_sources", "wireless bogus"));
    assert(settings.output_signalk_sources == 5 && settings.output_usb_sources == 1);
    assert(settings_set_value("output_usb_sources", R"(["wireless", "rs422_1", "nmea_pypilot"])"));
    assert(settings.output_usb_sources == 41);
    assert(settings_source_options("output_usb_sources").size() == 8);
    assert(settings_source_options("output_signalk_sources").size() == 5);
    assert(settings_source_options("input_usb").empty());
    assert(settings_set_value("output_signalk", "false"));
    settings_load();
    assert(settings.output_signalk_sources == 5 && !settings.output_signalk);
    std::string value;
    assert(settings_get_string("output_usb_sources", value));
    rapidjson::Document list;
    list.Parse(value.c_str());
    assert(list.IsArray() && list.Size() == 3 && list[1] == "rs422_1");
    assert(settings_set_value("output_usb_sources", "none"));
    assert(settings.output_usb_sources == 0);
    assert(settings_set_value("output_usb_sources", "\vwireless,\fusb_host\r\nrs422_2\t"));
    assert(settings_get_string("output_usb_sources",value));
    list.Parse(value.c_str());
    assert(list.IsArray() && list.Size()==3);
    assert(!settings_set_value("output_usb_sources", "none\tusb_host"));
    assert(!settings_set_value("output_usb_sources", "wireless\vnone"));
    assert(settings_set_value("output_usb_sources", " \tnone\r\n"));
    assert(settings.output_usb_sources==0);
    obsolete_alarm_files_check();
    // Current alarm settings use the threshold itself as the enable switch.
    extern void settings_read(rapidjson::Document &);
    rapidjson::Document legacy;
    legacy.Parse(R"({"weather_alarm_min_pressure":0,"weather_alarm_pressure_rate_value":4,
        "weather_alarm_lightning_distance":0,"depth_alarm_min":6,"depth_alarm_rate_value":0})");
    settings_read(legacy);
    assert(settings.weather_alarm_min_pressure==0 && settings.weather_alarm_pressure_rate_value==4);
    assert(settings.weather_alarm_lightning_distance==0 && settings.depth_alarm_min==6 && settings.depth_alarm_rate_value==0);
    assert(settings_set_value("course_alarm_error", "5"));
    assert(settings_set_value("course_alarm_error", "0"));
    settings_set_value("course_alarm_error", "3");
    assert(settings.course_alarm_error==0);
    assert(settings_set_value("weather_alarm_min_pressure", "980"));
    settings_set_value("weather_alarm_min_pressure", "5");
    assert(settings.weather_alarm_min_pressure==980);
    assert(settings_set_value("weather_alarm_min_pressure", "0"));
    settings_store();settings_load();
    assert(settings.weather_alarm_min_pressure==0 && settings.course_alarm_error==0);
    assert(settings.weather_alarm_pressure_rate_value==4 && settings.depth_alarm_min==6);
    auto keys=settings_keys();
    for (auto name:{"weather_alarm_pressure","weather_alarm_pressure_rate","weather_alarm_lightning","depth_alarm","depth_alarm_rate"})
        assert(!keys.count(name));
    // Old numeric masks and the previous USB bridge load, then save as arrays.
    legacy.Parse(R"({"output_signalk_sources":7,"forward_nmea_serial_to_serial":true})");
    settings_read(legacy);
    assert(settings.output_signalk_sources == 7 && settings.output_usb_sources == 4);
    assert(settings.output_usb_host_sources == 3);
    settings_store(); settings_load();
    assert(settings_get_string("output_signalk_sources", value));
    list.Parse(value.c_str()); assert(list.IsArray() && list.Size() == 3);
    assert(settings_set_value("rs422_2_baud_rate", "9600"));
    assert(!settings_set_value("rs422_2_baud_rate", "12345"));
    assert(settings.rs422_2_baud_rate == 9600);
    settings.wifi_channel = 6;
    settings_store();
    settings.wifi_channel = 1;
    settings_load();
    assert(settings.wifi_channel == 6);
    assert(settings_set_value("wifi_channel", "11"));
    assert(settings.wifi_channel == 11);
    assert(!settings_set_value("missing-setting", "1"));
    assert(settings_set_value("usb_host_baud_rate", "0"));
    assert(settings.usb_host_baud_rate == 0);
    assert(!settings_set_value("usb_host_baud_rate", "12345"));
    assert(settings.usb_host_baud_rate == 0);
    assert(settings_set_value("usb_host_baud_rate", "230400"));
    assert(settings.usb_host_baud_rate == 230400);
    settings_load(); // creates a backup of channel 11
    FILE *file = fopen("settings.json", "w");
    assert(file);
    fputs("{broken", file);
    fclose(file);
    settings.wifi_channel = 1;
    settings_load();
    assert(settings.wifi_channel == 11); // recover the valid backup
    // A legacy selection can be backed up before the LCD catalog is known.
    legacy.Parse(R"({"enabled_pages":"13","disabled_dashboard_pages":"two"})");
    settings_read(legacy);settings_store();settings_load();
    settings_dashboard_pages({"one","two","three"},{"A","AA","AB"});
    assert(settings.enabled_dashboard_pages=="A,AB");
    assert(settings_dashboard_disabled()=="two");
    assert(settings_set_value("enabled_dashboard_pages","aa, a"));
    assert(settings.enabled_dashboard_pages=="A,AA");
    assert(settings_set_value("enabled_dashboard_pages","\ta\vaa\f\r\n"));
    assert(settings.enabled_dashboard_pages=="A,AA");
    assert(settings_page_enabled("A") && settings_page_enabled("AA") && !settings_page_enabled("AB"));
    assert(!settings_set_value("enabled_dashboard_pages","ABC"));
    assert(!settings_set_value("enabled_dashboard_pages","1"));
    assert(!settings_set_value("enabled_dashboard_pages","Z"));
    assert(settings.enabled_dashboard_pages=="A,AA");
    assert(!settings_get_string("enabled_pages",value));
    assert(!settings_get_string("disabled_dashboard_pages",value));
    assert(!settings_get_string("dashboard_navigation_v2",value));

    // Internal IDs retain custom-page choices when their letter changes.
    settings_dashboard_pages({"one","three","two"},{"A","AA","AB"});
    assert(settings.enabled_dashboard_pages=="A,AB" && settings_dashboard_disabled()=="three");
    settings_store();settings_load();
    assert(settings.enabled_dashboard_pages=="A,AB");
    settings_dashboard_pages({"one","three","two","four"},{"A","AA","AB","AC"});
    assert(settings.enabled_dashboard_pages=="A,AB,AC"); // New pages start enabled.
    assert(settings_set_value("enabled_dashboard_pages","none"));
    settings_store();settings_load();assert(settings.enabled_dashboard_pages.empty());
    assert(settings_set_value("enabled_dashboard_pages","*"));
    assert(settings.enabled_dashboard_pages=="A,AA,AB,AC");

    legacy.Parse(R"({"enabled_pages":"2,4"})");settings_read(legacy);
    assert(settings.enabled_dashboard_pages=="AA,AC");
    legacy.Parse(R"({"enabled_pages":"A13"})");settings_read(legacy);
    assert(settings.enabled_dashboard_pages=="A,AB");
    legacy.Parse(R"({"enabled_pages":"A","disabled_dashboard_pages":"one four"})");settings_read(legacy);
    assert(settings.enabled_dashboard_pages=="AA,AB"); // Old IDs take precedence.
    legacy.Parse(R"({"enabled_dashboard_pages":"AC","disabled_dashboard_pages":"four"})");settings_read(legacy);
    assert(settings.enabled_dashboard_pages=="AC"); // New field takes precedence.
    legacy.Parse(R"({"enabled_dashboard_pages":"invalid!"})");settings_read(legacy);
    assert(settings.enabled_dashboard_pages=="AC");
    settings_store();settings_load();
    assert(settings.enabled_dashboard_pages=="AC");
    auto final_keys=settings_keys();
    assert(final_keys.count("enabled_dashboard_pages") && !final_keys.count("enabled_pages") &&
           !final_keys.count("disabled_dashboard_pages") && !final_keys.count("dashboard_navigation_v2"));

    // The real settings writer must preserve both destinations if staging fails.
    auto contents=[](const char *path) {std::ifstream f(path);return std::string(std::istreambuf_iterator<char>(f),{});};
    settings.wifi_channel=6;settings_store();
    const auto primary=contents("settings.json");
    const auto primary_temp="settings.json.tmp."+std::to_string(getpid());
    const auto backup_temp="settings.json.bak.tmp."+std::to_string(getpid());
    assert(mkdir(primary_temp.c_str(),0700)==0);
    settings.wifi_channel=11;settings_store();
    assert(contents("settings.json")==primary);
    assert(rmdir(primary_temp.c_str())==0);
    settings_load();assert(settings.wifi_channel==6);
    const auto backup=contents("settings.json.bak");
    settings.wifi_channel=11;settings_store();
    assert(mkdir(backup_temp.c_str(),0700)==0);
    settings_load();assert(settings.wifi_channel==11);
    assert(contents("settings.json.bak")==backup);
    assert(rmdir(backup_temp.c_str())==0);

    legacy.Parse(R"({"color_scheme":"none"})");settings_read(legacy);
    assert(settings.color_scheme=="dark");
    legacy.Parse(R"({"color_scheme":"light"})");settings_read(legacy);
    assert(settings.color_scheme=="day");
    for(const char *scheme:{"dark","day","night","sky","mars"}) {
        assert(settings_set_value("color_scheme",scheme));
        settings_load();assert(settings.color_scheme==scheme);
    }
    hardware=hardware_defaults(8*1024*1024);
    settings.contrast=31;settings_store();
    assert(!settings_keys().count("contrast"));
    std::string contrast;
    assert(!settings_get_string("contrast",contrast) && !settings_set_value("contrast","40"));
    assert(settings.contrast==31);
    settings_load();assert(settings.contrast==31);
    hardware=hardware_defaults(2*1024*1024);
    assert(settings_get_string("contrast",contrast) && contrast=="31");
    puts("PASS scheme migration and five presets; RGB hides contrast while mono calibration survives");

    remove("settings.json");
    remove("settings.json.bak");
    assert(chdir("/") == 0);
    assert(rmdir(directory) == 0);
}
