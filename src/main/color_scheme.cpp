/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#include "color_scheme.h"
#include "atomic_file.h"
#include <rapidjson/document.h>
#include <rapidjson/writer.h>
#include <rapidjson/stringbuffer.h>
#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>

namespace {
#ifdef __linux__
constexpr const char *filename="color-schemes.json";
#else
constexpr const char *filename="/storage/color-schemes.json";
#endif
constexpr size_t maximum_bytes=16384,maximum_custom=8;
struct scheme { std::string label; color_base_values colors; };
using schemes=std::map<std::string,scheme>;
struct storage { std::mutex mutex; schemes overrides; std::atomic<uint32_t> revision{1}; };
storage &state(){static storage s;return s;}
using Writer=rapidjson::Writer<rapidjson::StringBuffer>;
int builtin(const std::string &id) {
    for(size_t i=0;i<COLOR_SCHEME_COUNT;++i)if(id==color_scheme_names[i])return i;
    return -1;
}
scheme defaults(size_t index) {
    scheme s;s.label=color_scheme_labels[index];
    std::copy_n(color_scheme_rgb222[index],COLOR_BASE_COUNT,s.colors.begin());return s;
}
bool valid_id(const std::string &id) {
    if(id.empty()||id.size()>32||id[0]<'a'||id[0]>'z')return false;
    for(char c:id)if(!((c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='_'||c=='-'))return false;
    return id==canonical_color_scheme(id.c_str());
}
bool parse_scheme(const std::string &id,const rapidjson::Value &v,scheme &out,std::string &error) {
    if(!valid_id(id)||!v.IsObject()||!v.HasMember("label")||!v["label"].IsString()||
       !v.HasMember("colors")||!v["colors"].IsObject()||v["colors"].MemberCount()!=COLOR_BASE_COUNT) {
        error="Expected a scheme name and exactly ten RGB222 colors";return false;
    }
    out.label.assign(v["label"].GetString(),v["label"].GetStringLength());
    if(out.label.empty()||out.label.size()>48||std::any_of(out.label.begin(),out.label.end(),[](unsigned char c){return c<32||c==127;})) {
        error="Scheme labels must contain 1–48 printable bytes";return false;
    }
    for(size_t i=0;i<COLOR_BASE_COUNT;++i) {
        auto value=v["colors"].FindMember(color_roles[i].name);
        if(value==v["colors"].MemberEnd()||!value->value.IsUint()||value->value.GetUint()>63) {
            error="Each color must be an RGB222 integer from 0 to 63";return false;
        }
        out.colors[i]=value->value.GetUint();
    }
    const int index=builtin(id);if(index>=0)out.label=color_scheme_labels[index];
    return true;
}
void write_scheme(Writer &w,const std::string &id,const scheme &s,bool flags) {
    w.Key(id.c_str());w.StartObject();w.Key("label");w.String(s.label.c_str());
    w.Key("colors");w.StartObject();
    for(size_t i=0;i<COLOR_BASE_COUNT;++i){w.Key(color_roles[i].name);w.Uint(s.colors[i]);}
    w.EndObject();
    if(flags){w.Key("builtin");w.Bool(builtin(id)>=0);w.Key("modified");w.Bool(state().overrides.count(id));}
    w.EndObject();
}
size_t custom_count(const schemes &s) {
    return std::count_if(s.begin(),s.end(),[](const auto &entry){return builtin(entry.first)<0;});
}
void update_revision() {
    // A content revision also rejects stale drafts after an application restart.
    uint32_t hash=2166136261U;
    auto byte=[&](uint8_t c){hash=(hash^c)*16777619U;};
    auto text=[&](const std::string &s){for(unsigned char c:s)byte(c);byte(0);};
    for(const auto &role:color_roles) {
        text(role.name);byte(uint8_t(role.operation));byte(role.a);byte(role.b);byte(role.shade);
    }
    for(const auto &scheme:color_scheme_rgb222)for(uint8_t c:scheme)byte(c);
    for(const auto &entry:state().overrides) {
        text(entry.first);text(entry.second.label);for(uint8_t c:entry.second.colors)byte(c);
    }
    state().revision.store(hash?hash:1,std::memory_order_relaxed);
}
}

uint32_t color_schemes_revision(){return state().revision.load(std::memory_order_relaxed);}
color_base_values color_scheme_colors(const std::string &name) {
    const std::string id=canonical_color_scheme(name.c_str());
    std::lock_guard<std::mutex> guard(state().mutex);
    const auto found=state().overrides.find(id);
    return found==state().overrides.end()?defaults(color_scheme_index(id.c_str())).colors:found->second.colors;
}
std::vector<std::string> color_schemes_names() {
    std::lock_guard<std::mutex> guard(state().mutex);
    std::vector<std::string> names(color_scheme_names,color_scheme_names+COLOR_SCHEME_COUNT);
    for(const auto &entry:state().overrides)if(builtin(entry.first)<0)names.push_back(entry.first);
    return names;
}
void color_schemes_load() {
    std::lock_guard<std::mutex> guard(state().mutex);
    state().overrides.clear();update_revision();
    FILE *file=std::fopen(filename,"rb");if(!file)return;
    std::vector<char> bytes(maximum_bytes+1);
    const size_t n=std::fread(bytes.data(),1,bytes.size(),file);const bool failed=std::ferror(file);std::fclose(file);
    rapidjson::Document doc;std::string error;schemes loaded;
    bool ok=!failed&&n<bytes.size()&&!doc.Parse(bytes.data(),n).HasParseError()&&doc.IsObject()&&
        doc.HasMember("version")&&doc["version"].IsInt()&&doc["version"].GetInt()==1&&
        doc.HasMember("schemes")&&doc["schemes"].IsObject();
    if(ok)for(const auto &v:doc["schemes"].GetObject()) {
        const std::string id(v.name.GetString(),v.name.GetStringLength());scheme s;
        if(!parse_scheme(id,v.value,s,error)||!loaded.emplace(id,s).second){ok=false;break;}
    }
    if(ok&&custom_count(loaded)<=maximum_custom){state().overrides=std::move(loaded);update_revision();}
    else std::fprintf(stderr,"Invalid color-schemes.json; using built-in palettes\n");
}
std::string color_schemes_json() {
    std::lock_guard<std::mutex> guard(state().mutex);
    rapidjson::StringBuffer buffer;Writer w(buffer);w.StartObject();
    w.Key("revision");w.Uint(state().revision.load());w.Key("max_custom");w.Uint(maximum_custom);
    w.Key("schemes");w.StartObject();
    for(size_t i=0;i<COLOR_SCHEME_COUNT;++i) {
        auto found=state().overrides.find(color_scheme_names[i]);
        write_scheme(w,color_scheme_names[i],found==state().overrides.end()?defaults(i):found->second,true);
    }
    for(const auto &entry:state().overrides)if(builtin(entry.first)<0)write_scheme(w,entry.first,entry.second,true);
    w.EndObject();w.EndObject();return buffer.GetString();
}
bool color_schemes_update(const std::string &message,std::string &error) {
    rapidjson::Document doc;
    if(message.size()>maximum_bytes||doc.Parse(message.data(),message.size()).HasParseError()||!doc.IsObject()||
       !doc.HasMember("action")||!doc["action"].IsString()||
       !doc.HasMember("revision")||!doc["revision"].IsUint()) {
        error="Expected a scheme action and revision";return false;
    }
    const std::string action=doc["action"].GetString();
    std::string id;
    if(action!="restore_all") {
        if(!doc.HasMember("id")||!doc["id"].IsString()){error="Expected a scheme id";return false;}
        id.assign(doc["id"].GetString(),doc["id"].GetStringLength());
        if(!valid_id(id)){error="Invalid scheme id";return false;}
    }
    std::lock_guard<std::mutex> guard(state().mutex);
    if(doc["revision"].GetUint()!=state().revision.load()){error="Color schemes changed; reopen the editor before saving";return false;}
    auto updated=state().overrides;
    if(action=="restore_all")updated.clear();
    else if(action=="save") {
        scheme value;if(!parse_scheme(id,doc,value,error))return false;
        const int index=builtin(id);
        if(index>=0&&value.colors==defaults(index).colors)updated.erase(id);
        else updated[id]=std::move(value);
        if(custom_count(updated)>maximum_custom){error="At most eight custom color schemes can be saved";return false;}
    } else if(action=="restore"&&builtin(id)>=0)updated.erase(id);
    else if(action=="delete"&&builtin(id)<0&&updated.erase(id)) {}
    else {error="Invalid scheme action";return false;}
    rapidjson::StringBuffer buffer;Writer w(buffer);w.StartObject();w.Key("version");w.Uint(1);
    w.Key("schemes");w.StartObject();for(const auto &entry:updated)write_scheme(w,entry.first,entry.second,false);
    w.EndObject();w.EndObject();
    if(!atomic_file_write(filename,buffer.GetString(),buffer.GetSize())){error="Could not save color schemes";return false;}
    state().overrides=std::move(updated);update_revision();return true;
}
