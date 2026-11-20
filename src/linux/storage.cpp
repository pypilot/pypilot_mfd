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
#include <stdexcept>
#include <cstdio>
#include <vector>

std::string linux_shared_data_dir(const std::string &user_home, const std::string &legacy_state_home)
{
    namespace fs=std::filesystem;
    if(user_home.empty()) throw std::runtime_error("Set --data-dir when HOME is unavailable");
    const fs::path target=fs::path(user_home)/".pypilot_mfd";
    const fs::path pending=target/".migration-source";
    std::vector<fs::path> roots;
    if(!legacy_state_home.empty()) roots.push_back(fs::path(legacy_state_home)/"pypilot_mfd");
    roots.push_back(fs::path(user_home)/".local/state/pypilot_mfd");
    std::vector<fs::path> profiles;
    for(const auto &root:roots) for(const char *mode:{"rgb","mono"}) profiles.push_back(root/mode);

    fs::path source;
    if(fs::exists(pending)) {
        std::ifstream marker(pending);std::string path;std::getline(marker,path);
        for(const auto &profile:profiles) if(profile.string()==path) source=profile;
        if(source.empty() || !fs::is_directory(source))
            throw std::runtime_error("Cannot resume shared-profile migration: "+pending.string());
    } else if(!fs::exists(target) || fs::is_empty(target)) {
        // Prefer RGB so switching the rendering mode cannot choose a different
        // source. The old mono directory remains available through --data-dir.
        for(const auto &profile:profiles)
            if(fs::is_directory(profile) && !fs::is_empty(profile)) {source=profile;break;}
        fs::create_directories(target);
        if(!source.empty()) {
            std::ofstream marker(pending);marker<<source.string()<<'\n';marker.close();
            if(!marker) throw std::runtime_error("Cannot record shared-profile migration");
        }
    }
    fs::create_directories(target);
    if(!source.empty()) {
        for(const auto &file:fs::directory_iterator(source)) {
            if(!file.is_regular_file() || file.is_symlink()) continue;
            const fs::path destination=target/file.path().filename();
            if(fs::exists(destination)) continue;
            const fs::path temporary=destination.string()+".import-tmp";
            fs::copy_file(file.path(),temporary,fs::copy_options::overwrite_existing);
            fs::permissions(temporary,fs::perms::owner_read|fs::perms::owner_write);
            fs::rename(temporary,destination);
        }
        fs::remove(pending);
        std::fprintf(stderr,"Imported shared state from %s (original retained)\n",source.c_str());
    }
    return target.string();
}
