/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#include "atomic_file.h"
#include <cassert>
#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>
#include <sys/wait.h>

namespace fs=std::filesystem;
enum Fault {none,short_write,flush_error,file_sync_error,close_error,rename_error,directory_sync_error,crash_before_rename};
static Fault fault=none;
static std::string target;
static std::vector<std::string> events;
static bool concurrent;
static std::string read(const fs::path &p) {std::ifstream f(p);return {std::istreambuf_iterator<char>(f),{}};}
extern "C" {
size_t __real_fwrite(const void *,size_t,size_t,FILE *);
int __real_fflush(FILE *);
int __real_fsync(int);
int __real_fclose(FILE *);
int __real_rename(const char *,const char *);
size_t __wrap_fwrite(const void *p,size_t s,size_t n,FILE *f) {
    events.push_back("write");return __real_fwrite(p,s,fault==short_write?n/2:n,f);
}
int __wrap_fflush(FILE *f) {
    events.push_back("flush");if(fault==flush_error) {errno=EIO;return EOF;}return __real_fflush(f);
}
int __wrap_fsync(int fd) {
    struct stat status;assert(fstat(fd,&status)==0);bool directory=S_ISDIR(status.st_mode);
    events.push_back(directory?"sync-directory":"sync-file");
    if(fault==(directory?directory_sync_error:file_sync_error)) {errno=EIO;return -1;}
    return __real_fsync(fd);
}
int __wrap_fclose(FILE *f) {
    events.push_back("close");int result=__real_fclose(f);
    if(fault==close_error) {errno=EIO;return EOF;}return result;
}
int __wrap_rename(const char *from,const char *to) {
    events.push_back("rename");
    if(concurrent) return __real_rename(from,to);
    assert(to==target && read(to)=="old complete JSON");
    assert(read(from)=="new complete JSON");
    if(fault==crash_before_rename) _exit(99);
    if(fault==rename_error) {errno=EACCES;return -1;}
    return __real_rename(from,to);
}
}
int main()
{
    char directory[]="/tmp/mfd-atomic-test.XXXXXX";assert(mkdtemp(directory));
    for(const char *name:{"settings.json","settings.json.bak","dashboard.json"}) {
        target=(fs::path(directory)/name).string();
        const auto temporary=target+".tmp."+std::to_string(getpid());
        for(Fault failure:{short_write,flush_error,file_sync_error,close_error,rename_error}) {
            std::ofstream(target)<<"old complete JSON";events.clear();fault=failure;
            assert(!atomic_file_write(target,"new complete JSON",17));fault=none;
            assert(read(target)=="old complete JSON" && !fs::exists(temporary));
        }
        fs::create_directory(temporary);
        assert(!atomic_file_write(target,"new complete JSON",17));assert(read(target)=="old complete JSON");
        fs::remove(temporary);
        fault=crash_before_rename;
        pid_t pid=fork();assert(pid>=0);
        if(!pid) {atomic_file_write(target,"new complete JSON",17);_exit(1);}
        int status;assert(waitpid(pid,&status,0)==pid && WIFEXITED(status) && WEXITSTATUS(status)==99);fault=none;
        const auto interrupted=target+".tmp."+std::to_string(pid);
        assert(read(target)=="old complete JSON" && read(interrupted)=="new complete JSON");
        events.clear();assert(atomic_file_write(target,"new complete JSON",17));
        assert(read(target)=="new complete JSON" && !fs::exists(temporary));
        fs::remove(interrupted);
        assert((events==std::vector<std::string>{"write","flush","sync-file","close","rename","sync-directory"}));
        assert((fs::status(target).permissions() & fs::perms::mask)==(fs::perms::owner_read|fs::perms::owner_write));
        std::ofstream(target)<<"old complete JSON";fault=directory_sync_error;
        assert(atomic_file_write(target,"new complete JSON",17));fault=none;
        assert(read(target)=="new complete JSON"); // Rename already committed: caller must update its cache.
    }
    concurrent=true;std::ofstream(target)<<"old complete JSON";
    const std::string a(65536,'a'),b(65536,'b');
    std::vector<pid_t> writers;
    for(const auto &value:{a,b}) {
        const pid_t pid=fork();assert(pid>=0);
        if(!pid) {for(int i=0;i<20;++i) if(!atomic_file_write(target,value.data(),value.size())) _exit(1);_exit(0);}
        writers.push_back(pid);
    }
    while(!writers.empty()) {
        const auto value=read(target);assert(value=="old complete JSON" || value==a || value==b);
        for(auto it=writers.begin();it!=writers.end();) {
            int status;const auto ended=waitpid(*it,&status,WNOHANG);assert(ended>=0);
            if(ended) {assert(WIFEXITED(status) && WEXITSTATUS(status)==0);it=writers.erase(it);}else ++it;
        }
    }
    fs::remove_all(directory);
    std::cout<<"PASS atomic settings/backup/dashboard writes: failures, interruption/retry, sync order, private permissions and concurrent processes\n";
}
