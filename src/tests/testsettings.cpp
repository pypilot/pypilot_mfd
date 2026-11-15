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
    remove("settings.json");
    remove("settings.json.bak");
    assert(chdir("/") == 0);
    assert(rmdir(directory) == 0);
}
