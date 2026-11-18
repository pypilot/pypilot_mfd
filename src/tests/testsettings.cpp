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
#include <unistd.h>
#include <rapidjson/document.h>
#include <rapidjson/prettywriter.h>
#include <rapidjson/stringbuffer.h>
#include "settings.h"

unsigned error_count;
void sensors_write_transmitters(rapidjson::PrettyWriter<rapidjson::StringBuffer> &writer, bool)
{
    writer.StartObject();
    writer.EndObject();
}
void sensors_read_transmitters(const rapidjson::Value &) {}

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
    // Old numeric masks and the previous USB bridge load, then save as arrays.
    extern void settings_read(rapidjson::Document &);
    rapidjson::Document legacy;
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
    // Legacy letter selections acquire enabled dashboard numbers. Console and
    // web edits use the same setting; persisted IDs survive page reordering.
    settings_dashboard_pages({"one", "two", "three"});
    assert(settings_get_string("enabled_pages", value) && value == "ABCD123");
    assert(settings_set_value("enabled_pages", "AB13"));
    assert(settings.disabled_dashboard_pages == "two");
    assert(settings_set_value("wifi_channel", "6"));
    assert(settings_get_string("enabled_pages", value) && value == "AB13");
    settings_dashboard_pages({"three", "one", "two"});
    assert(settings_get_string("enabled_pages", value) && value == "AB12");
    settings_store(); settings_load();
    assert(settings.enabled_pages == "AB12" && settings.disabled_dashboard_pages == "two");
    assert(settings_set_value("disabled_dashboard_pages", "one"));
    assert(settings_get_string("enabled_pages", value) && value == "AB13");
    legacy.Parse(R"({"enabled_pages":"AB","disabled_dashboard_pages":"two"})");
    settings_read(legacy);
    assert(settings.enabled_pages == "AB12");
    settings_dashboard_pages({"three", "one", "two", "four"});
    assert(settings.enabled_pages == "AB124");
    assert(settings_set_value("enabled_pages", "A"));
    settings_store(); settings_load();
    assert(settings_get_string("enabled_pages", value) && value == "A");
    legacy.Parse(R"({"enabled_pages":"2"})");
    settings_read(legacy);
    assert(settings.enabled_pages == "2" && settings.disabled_dashboard_pages == "four three two");
    assert(settings_set_value("enabled_pages", ""));
    assert(settings_get_string("enabled_pages", value) && value.empty());
    // Multi-digit dashboard numbers must not alias page 1 or native letters.
    std::vector<std::string> many;
    for (int i=1;i<=28;++i) many.push_back("dashboard_"+std::to_string(i));
    settings_dashboard_pages(many);
    assert(settings_set_value("enabled_pages", "AC,1,12,28"));
    assert(settings.enabled_pages == "AC,1,12,28");
    assert(settings_page_enabled("A") && settings_page_enabled("1") && settings_page_enabled("12"));
    assert(!settings_page_enabled("2") && !settings_page_enabled("B"));
    assert(settings_set_value("enabled_pages", "12"));
    assert(settings_page_enabled("12") && !settings_page_enabled("1") && !settings_page_enabled("2"));
    assert(settings_set_value("enabled_pages", "A4")); // legacy compact mixed selection
    assert(settings.enabled_pages == "A,4");
    assert(settings_set_value("enabled_pages", "B 2 28"));
    assert(settings.enabled_pages == "B,2,28");
    settings_store(); settings_load();
    assert(settings.enabled_pages == "B,2,28");
    std::reverse(many.begin(),many.end());settings_dashboard_pages(many);
    assert(settings.enabled_pages == "B,1,27"); // stable IDs follow the reordered pages

    remove("settings.json");
    remove("settings.json.bak");
    assert(chdir("/") == 0);
    assert(rmdir(directory) == 0);
}
