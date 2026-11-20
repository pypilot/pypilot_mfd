/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#pragma once
#include <cstdio>
#include <mutex>
#include <string>
#ifdef __linux__
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

// Never truncate the destination. LittleFS commits a file on close and makes
// rename atomic; Linux also syncs the file and its directory for durability.
// Success means the rename committed. A later directory-sync error cannot undo
// it, so report that error without letting callers retain stale in-memory data.
inline bool atomic_file_write(const std::string &filename, const char *data, size_t size)
{
    static std::mutex mutex;
    std::lock_guard<std::mutex> guard(mutex);
    std::string temporary=filename+".tmp";
#ifdef __linux__
    // Two Linux display processes may share a profile. Their staging files
    // must differ, otherwise one writer could truncate the other's open file.
    temporary+='.'+std::to_string(getpid());
    const auto slash=filename.find_last_of('/');
    const std::string parent=slash==std::string::npos ? "." : slash==0 ? "/" : filename.substr(0,slash);
    const int directory=open(parent.c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC);
    if(directory<0) return false;
#endif
    FILE *file=std::fopen(temporary.c_str(),"wb");
    bool ok=false;
    if(file) {
        ok=true;
#ifdef __linux__
        // Atomic replacement must not widen the permissions of private state.
        if(fchmod(fileno(file),0600)) ok=false;
#endif
        if(ok) ok=std::fwrite(data,1,size,file)==size;
        if(std::fflush(file)) ok=false;
#ifdef __linux__
        if(ok && fsync(fileno(file))) ok=false;
#endif
        if(std::fclose(file)) ok=false;
        if(ok) ok=std::rename(temporary.c_str(),filename.c_str())==0;
        if(!ok) std::remove(temporary.c_str());
    }
#ifdef __linux__
    if(ok && fsync(directory)) std::perror("JSON saved, but syncing its directory failed");
    close(directory);
#endif
    return ok;
}
