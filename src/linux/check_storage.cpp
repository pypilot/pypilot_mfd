/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#include "storage.h"
#include <filesystem>
#include <fstream>
#include <cassert>
#include <cstdlib>
#include <iostream>
namespace fs=std::filesystem;
static void put(const fs::path &p,const std::string &s) {fs::create_directories(p.parent_path());std::ofstream(p)<<s;}
static std::string get(const fs::path &p) {std::ifstream f(p);return {std::istreambuf_iterator<char>(f),{}};}
int main()
{
    char directory[]="/tmp/mfd-storage-test.XXXXXX";assert(mkdtemp(directory));
    fs::path home=directory,legacy=home/".local/state/pypilot_mfd",shared=home/".pypilot_mfd";
    put(legacy/"rgb/settings.json","rgb settings");put(legacy/"mono/settings.json","mono settings");
    put(legacy/"rgb/dashboard.json","layouts");put(legacy/"rgb/settings.json.bak","backup");
    put(legacy/"rgb/signalk-token","test-token");put(legacy/"rgb/history.eeprom",std::string(65536,'x'));
    put(legacy/"rgb/console.history","dashboard A\n");
    assert(linux_shared_data_dir(home.string())==shared.string());
    for(const auto &f:fs::directory_iterator(legacy/"rgb")) assert(get(shared/f.path().filename())==get(f.path()));
    assert(get(legacy/"mono/settings.json")=="mono settings");
    assert(!fs::exists(shared/"rgb") && !fs::exists(shared/"mono"));
    put(shared/"settings.json","shared edits");
    assert(linux_shared_data_dir(home.string())==shared.string());assert(get(shared/"settings.json")=="shared edits");
    assert(get(legacy/"rgb/settings.json")=="rgb settings");
    assert(!fs::exists(shared/".migration-source"));
    fs::remove_all(shared);
    // Resume an interrupted import without replacing a completed shared file.
    put(shared/".migration-source",(legacy/"rgb").string()+"\n");put(shared/"settings.json","keep me");
    put(shared/"dashboard.json.import-tmp","incomplete");
    linux_shared_data_dir(home.string());
    assert(get(shared/"settings.json")=="keep me" && get(shared/"dashboard.json")=="layouts");
    assert(!fs::exists(shared/"dashboard.json.import-tmp"));
    fs::remove_all(shared);fs::remove_all(legacy/"rgb");
    linux_shared_data_dir(home.string());assert(get(shared/"settings.json")=="mono settings");
    fs::remove_all(shared);
    const auto xdg=home/"old-state";put(xdg/"pypilot_mfd/rgb/settings.json","xdg rgb");
    linux_shared_data_dir(home.string(),xdg.string());assert(get(shared/"settings.json")=="xdg rgb");
    fs::remove_all(home);
    std::cout<<"PASS shared storage: RGB preferred, mono/XDG fallback, original files retained, interrupted import resumes, existing edits preserved\n";
}
