/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include <vector>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "whitespace_tokenizer.h"

#include <esp_log.h>
#ifndef __linux__
#include <esp_littlefs.h>
#include <esp_wifi_types_generic.h>
#endif

#include <rapidjson/document.h>
#include <rapidjson/prettywriter.h>
#include <rapidjson/stringbuffer.h>

#include "utils.h"
#include "settings.h"
#include "hardware.h"
#include "atomic_file.h"
#ifdef CONFIG_IDF_TARGET_ESP32S3
#include "usb_serial_protocol.h"
#include "dashboard_layout.h"
#include <mutex>
#include <set>
#endif

#define TAG "settings"

using PrettyWriter = rapidjson::PrettyWriter<rapidjson::StringBuffer>;

void sensors_write_transmitters(PrettyWriter &writer, bool info);
void sensors_read_transmitters(const rapidjson::Value &t);

#define MAGIC "3A61CF00"

settings_t settings;
bool pypilot_service_mode = false;

void settings_apply_service_mode()
{
    if (!pypilot_service_mode) return;
    settings.input_usb = settings.output_usb = false;
    settings.output_nmea_pypilot = false;
    settings.input_nmea_signalk = settings.output_nmea_signalk = false;
    settings.input_nmea_tcp_client = settings.output_nmea_tcp_client = false;
    settings.input_nmea_tcp_server = settings.output_nmea_tcp_server = false;
    settings.input_signalk = settings.output_signalk = false;
#ifdef CONFIG_IDF_TARGET_ESP32S3
    settings.input_usb_host = settings.output_usb_host = false;
    settings.input_rs422_1 = settings.output_rs422_1 = false;
    settings.input_rs422_2 = settings.output_rs422_2 = false;
#endif
}

#ifdef __linux__
static std::string settings_filename = "settings.json";
#else
static std::string settings_filename = "/storage/settings.json";
#endif
bool force_wifi_ap_mode = false;
uint8_t hw_version;

#ifdef CONFIG_IDF_TARGET_ESP32S3
namespace {
std::mutex dashboard_pages_mutex;
std::vector<std::string> dashboard_page_ids, dashboard_letters;
std::set<std::string> enabled_dashboard_ids;
bool dashboard_pages_ready;
enum class page_selection_kind { none, letters, legacy_numbers, legacy_disabled, legacy_letters };
page_selection_kind pending_selection = page_selection_kind::letters;
std::string pending_page_selection = "*";

bool parse_page_letters(const std::string &selection, std::set<std::string> &letters)
{
    std::string input=selection;
    for (auto &c:input) {
        if (c==',') c=' ';
        else if (c>='a' && c<='z') c-='a'-'A';
    }
    if (input=="*" || input=="ALL") { letters.insert("*"); return true; }
    if (input=="NONE") return true;
    whitespace_tokenizer words(input);
    for (std::string token;words.next(token);) {
        if (token.size()>2 || !std::all_of(token.begin(),token.end(),[](char c){return c>='A' && c<='Z';})) return false;
        letters.insert(token);
    }
    return true;
}

std::set<unsigned> legacy_page_numbers(const std::string &selection)
{
    std::set<unsigned> result;
    const bool separated=selection.find_first_of(", \t\r\n")!=std::string::npos;
    std::string input=selection; std::replace(input.begin(),input.end(),',',' ');
    whitespace_tokenizer words(input);
    for (std::string token;words.next(token);) {
        const bool numeric=std::all_of(token.begin(),token.end(),[](char c){return c>='0' && c<='9';});
        if (numeric && (separated || dashboard_page_ids.size()>9)) {
            unsigned number=0;
            for(char c:token) { number=number*10+c-'0'; if(number>dashboard_max_pages) break; }
            if(number && number<=dashboard_max_pages) result.insert(number);
        } else for(char c:token) if(c>='1' && c<='9') result.insert(c-'0');
    }
    return result;
}

void sync_page_selection()
{
    if (!dashboard_pages_ready) return;
    if (pending_selection!=page_selection_kind::none) {
        std::set<std::string> selected;
        if (pending_selection==page_selection_kind::letters) parse_page_letters(pending_page_selection,selected);
        else if (pending_selection==page_selection_kind::legacy_disabled) {
            whitespace_tokenizer words(pending_page_selection);
            for(std::string id;words.next(id);) selected.insert(id);
        } else if (pending_selection==page_selection_kind::legacy_letters)
            for(char c:pending_page_selection) if(c>='A' && c<='Z') selected.insert(std::string(1,c));
        const auto numbers=pending_selection==page_selection_kind::legacy_numbers ?
            legacy_page_numbers(pending_page_selection) : std::set<unsigned>{};
        enabled_dashboard_ids.clear();
        for(size_t i=0;i<dashboard_page_ids.size();++i) {
            bool enabled=pending_selection==page_selection_kind::legacy_disabled ? !selected.count(dashboard_page_ids[i]) :
                pending_selection==page_selection_kind::legacy_numbers ? numbers.count(i+1) :
                selected.count("*") || selected.count(dashboard_letters[i]);
            if(enabled) enabled_dashboard_ids.insert(dashboard_page_ids[i]);
        }
        pending_selection=page_selection_kind::none;
        pending_page_selection.clear();
    }
    std::vector<std::string> enabled;
    for(size_t i=0;i<dashboard_page_ids.size();++i)
        if(enabled_dashboard_ids.count(dashboard_page_ids[i])) enabled.push_back(dashboard_letters[i]);
    std::sort(enabled.begin(),enabled.end(),[](const auto &a,const auto &b){
        return a.size()!=b.size() ? a.size()<b.size() : a<b;
    });
    settings.enabled_dashboard_pages.clear();
    for(const auto &letter:enabled) {
        if(!settings.enabled_dashboard_pages.empty()) settings.enabled_dashboard_pages+=',';
        settings.enabled_dashboard_pages+=letter;
    }
}
}

bool settings_page_enabled(const std::string &letter)
{
    std::lock_guard<std::mutex> guard(dashboard_pages_mutex);
    for(size_t i=0;i<dashboard_letters.size();++i)
        if(dashboard_letters[i]==letter) return enabled_dashboard_ids.count(dashboard_page_ids[i]);
    return false;
}

// Web clients use IDs to refer to pages while editing. This is derived state,
// not another setting stored alongside the human-readable letter selection.
std::string settings_dashboard_disabled()
{
    std::lock_guard<std::mutex> guard(dashboard_pages_mutex);
    std::set<std::string> disabled;
    for(const auto &id:dashboard_page_ids) if(!enabled_dashboard_ids.count(id)) disabled.insert(id);
    std::string result;
    for(const auto &id:disabled) { if(!result.empty()) result+=' ';result+=id; }
    return result;
}

void settings_dashboard_enable(const std::string &id, bool enabled)
{
    std::lock_guard<std::mutex> guard(dashboard_pages_mutex);
    if(std::find(dashboard_page_ids.begin(),dashboard_page_ids.end(),id)==dashboard_page_ids.end()) return;
    if(enabled) enabled_dashboard_ids.insert(id); else enabled_dashboard_ids.erase(id);
    sync_page_selection();
}

void settings_select_pages(const std::string &letters)
{
    std::lock_guard<std::mutex> guard(dashboard_pages_mutex);
    std::set<std::string> parsed;
    if(!parse_page_letters(letters,parsed)) return;
    pending_selection=page_selection_kind::letters;
    pending_page_selection=letters;
    settings.enabled_dashboard_pages=letters;
    sync_page_selection();
}

void settings_dashboard_pages(const std::vector<std::string> &ids, const std::vector<std::string> &letters)
{
    std::lock_guard<std::mutex> guard(dashboard_pages_mutex);
    if(ids.size()!=letters.size()) return;
    if(dashboard_pages_ready && pending_selection==page_selection_kind::none) {
        for(const auto &id:ids)
            if(std::find(dashboard_page_ids.begin(),dashboard_page_ids.end(),id)==dashboard_page_ids.end()) enabled_dashboard_ids.insert(id);
        for(auto it=enabled_dashboard_ids.begin();it!=enabled_dashboard_ids.end();)
            if(std::find(ids.begin(),ids.end(),*it)==ids.end()) it=enabled_dashboard_ids.erase(it);else ++it;
    }
    dashboard_page_ids=ids;dashboard_letters=letters;dashboard_pages_ready=true;
    sync_page_selection();
}
#endif

void settings_t::defaults() {
#define SET_DEFAULT(type, name, def, ...) name = def;
    SETTINGS_FIELDS(SET_DEFAULT)
#undef SET_DEFAULT
    if (this==&settings && pypilot_service_mode) {
        input_nmea_pypilot = true;
        pypilot_addr = "127.0.0.1";
        settings_apply_service_mode();
    }
#ifdef CONFIG_IDF_TARGET_ESP32S3
    if(this==&settings) settings_select_pages(enabled_dashboard_pages);
#endif
}

/* read settings from json document into settings_t
   if defaults is true, replace invalid or missing values in document with default ones
   otherwise do not modify the current settings
*/

static bool read_field(std::string &x, const rapidjson::Value& v)
{
    if(v.IsString()) {
        x = v.GetString();
        return true;
    }
    
    rapidjson::StringBuffer buffer;
    PrettyWriter writer(buffer);
    //    writer.SetIndent(' ', 2);  // optional: 2 spaces (default is 4)

    v.Accept(writer);
    x = buffer.GetString();
    return true;
}

static bool read_field(bool &x, const rapidjson::Value& v)
{
    if(v.IsBool()) {
        x = v.GetBool();
        return true;
    }

    if(v.IsNumber()) {
        if(v.GetDouble() == 0)
            x = false;
        else
            x = true;
        return true;
    }
    
    if(v.IsString()) {
        std::string b = v.GetString();
        if(b == "true")
            x = true;
        else if(b == "false")
            x = false;
        else
            return false;
        return true;
    }
    return false;
}

bool read_field(float &x, const rapidjson::Value& v)
{
    if (v.IsNumber()) {
        x = v.GetDouble();
        return true;
    }

    if (v.IsString()) {
        const char *s = v.GetString();
        char* end;
        errno = 0;
        double d = std::strtod(s, &end);
        if (errno != 0 || end == s || *end != '\0')
            return false;
        x = d;
        return true;
    }
    return false;
}

static bool read_field(int &x, const rapidjson::Value& v)
{
    float y;
    if(read_field(y, v)) {
        x = y;
        return true;
    }
    return false;
}

static bool read_field(int &x, const rapidjson::Value& v, int min, int max, bool onoff = false) {
    int y;
    if(!read_field(y, v))
        return false;
    if(!(onoff && y == 0) && (y < min || y > max))
        return false;
    x = y;
    return true;
}

static bool read_field(uint8_t& x, const rapidjson::Value& v) {
    int y;
    if(read_field(y, v)) {
        x = y;
        return true;
    }
    return false;
}

static bool read_field(OutputSources &x, const rapidjson::Value &v, unsigned allowed)
{
    unsigned mask = 0;
    if(v.IsUint()) { // Migrate previously saved numeric selections.
        mask = v.GetUint();
    } else if(v.IsArray()) {
        for(const auto &value : v.GetArray()) {
            if(!value.IsString()) return false;
            unsigned bit = 0;
            for(const auto &entry : output_source_names)
                if(value == entry.name) bit = unsigned(entry.source);
            if(!bit) return false;
            mask |= bit;
        }
    } else return false;
    if(mask & ~allowed) return false;
    x = mask;
    return true;
}

template<typename T, typename... Args>
static unsigned source_mask(const T &, Args...) { return 0; }
static unsigned source_mask(const OutputSources &, unsigned allowed) { return allowed; }

static unsigned source_options_mask(const std::string &key)
{
#define SOURCE_OPTIONS(type, name, def, ...) \
    if(key == #name) return source_mask(settings.name __VA_OPT__(,) __VA_ARGS__);
    SETTINGS_FIELDS(SOURCE_OPTIONS)
#undef SOURCE_OPTIONS
    return 0;
}

std::vector<std::string> settings_source_options(const std::string &key)
{
    unsigned allowed = source_options_mask(key);
    std::vector<std::string> result;
    for(const auto &entry : output_source_names)
        if(allowed & unsigned(entry.source)) result.emplace_back(entry.name);
    return result;
}

static bool read_field(ChoiceColorScheme& x, const rapidjson::Value& v) {
    if(!v.IsString())return false;
    x.set(canonical_color_scheme(v.GetString()));
    return true;
}
static bool read_field(SettingsChoice& x, const rapidjson::Value& v) {
    if(v.IsString()) {
        x.set(v.GetString());
        return true;
    }
    return false;
}
 
void settings_read(rapidjson::Document &s)
{
#ifdef CONFIG_IDF_TARGET_ESP32S3
    const int previous_host_baud = settings.usb_host_baud_rate;
    const int previous_rs422_baud[] = {settings.rs422_1_baud_rate, settings.rs422_2_baud_rate};
    const std::string previous_page_selection = settings.enabled_dashboard_pages;
#endif
#define VISIT_FIELD(type, name, def, ...)        \
    if(s.HasMember(#name))                       \
        read_field(settings.name, s[#name]  __VA_OPT__(,) __VA_ARGS__);
    SETTINGS_FIELDS(VISIT_FIELD)
#undef VISIT_FIELD

    // Older files (and cached web pages) have an enable flag as well as a
    // threshold. New settings store just the threshold, with zero meaning off.
    auto migrate_alarm = [&](const char *name, int &threshold, int default_value) {
        auto flag = s.FindMember(name);
        bool enabled;
        if (flag == s.MemberEnd() || !read_field(enabled, flag->value)) return;
        if (!enabled) threshold = 0;
        else if (!threshold) threshold = default_value;
    };
    migrate_alarm("anchor_alarm", settings.anchor_alarm_distance, 10);
    migrate_alarm("course_alarm", settings.course_alarm_error, 5);
    migrate_alarm("weather_alarm_pressure", settings.weather_alarm_min_pressure, 980);
    migrate_alarm("weather_alarm_pressure_rate", settings.weather_alarm_pressure_rate_value, 10);
    migrate_alarm("weather_alarm_lightning", settings.weather_alarm_lightning_distance, 10);
    migrate_alarm("depth_alarm", settings.depth_alarm_min, 5);
    migrate_alarm("depth_alarm_rate", settings.depth_alarm_rate_value, 1);

#ifdef CONFIG_IDF_TARGET_ESP32S3
    if (s.HasMember("enabled_dashboard_pages") && s["enabled_dashboard_pages"].IsString()) {
        std::lock_guard<std::mutex> guard(dashboard_pages_mutex);
        std::set<std::string> letters;
        if(parse_page_letters(settings.enabled_dashboard_pages,letters)) {
            pending_selection=page_selection_kind::letters;
            pending_page_selection=settings.enabled_dashboard_pages;
            settings.dashboard_navigation_v2=true; // New files use dashboard-only indexes.
            sync_page_selection();
        } else settings.enabled_dashboard_pages=previous_page_selection;
    } else if(s.HasMember("disabled_dashboard_pages") && s["disabled_dashboard_pages"].IsString()) {
        std::lock_guard<std::mutex> guard(dashboard_pages_mutex);
        pending_selection=page_selection_kind::legacy_disabled;
        pending_page_selection=s["disabled_dashboard_pages"].GetString();
        sync_page_selection();
    } else if(s.HasMember("enabled_pages") && s["enabled_pages"].IsString()) {
        std::lock_guard<std::mutex> guard(dashboard_pages_mutex);
        pending_page_selection=s["enabled_pages"].GetString();
        pending_selection=pending_page_selection.empty() || pending_page_selection.find_first_of("0123456789")!=std::string::npos ?
            page_selection_kind::legacy_numbers : page_selection_kind::legacy_letters;
        sync_page_selection();
    }
#endif

    if(settings.ap_ssid.size() < 4)
        settings.ap_ssid = DEF_SSID;

    uint8_t &channel = settings.wifi_channel;
    if(channel != 1 && channel != 6 && channel != 11)
        channel = DEF_WIFI_CHANNEL;

    int &usb_baud_rate = settings.usb_baud_rate;
    if(usb_baud_rate != 38400 && usb_baud_rate != 115200)
        usb_baud_rate = 115200;

#ifdef CONFIG_IDF_TARGET_ESP32S3
    if (!usb_serial_baud_valid(settings.usb_host_baud_rate))
        settings.usb_host_baud_rate = usb_serial_baud_valid(previous_host_baud) ? previous_host_baud : 38400;
    int *rates[] = {&settings.rs422_1_baud_rate, &settings.rs422_2_baud_rate};
    for(int i = 0; i < 2; ++i)
        if(!usb_serial_baud_valid(*rates[i])) *rates[i] = previous_rs422_baud[i];

    // Preserve the former USB device/host bridge when loading an older file.
    if(s.HasMember("forward_nmea_serial_to_serial") &&
       s["forward_nmea_serial_to_serial"].IsBool() && s["forward_nmea_serial_to_serial"].GetBool()) {
        if(!s.HasMember("output_usb_sources")) settings.output_usb_sources.mask |= unsigned(OutputSource::usb_host);
        if(!s.HasMember("output_usb_host_sources")) settings.output_usb_host_sources.mask |= unsigned(OutputSource::usb);
    }
#endif

    settings_apply_service_mode();
    const std::string &loglevel = settings.loglevel;
    if(loglevel == "none")
        esp_log_level_set("*", ESP_LOG_NONE);
    else if(loglevel == "error")
        esp_log_level_set("*", ESP_LOG_ERROR);
    else if(loglevel == "warn")
        esp_log_level_set("*", ESP_LOG_WARN);
    else if(loglevel == "info")
        esp_log_level_set("*", ESP_LOG_INFO);
    else if(loglevel == "debug")
        esp_log_level_set("*", ESP_LOG_DEBUG);
    else if(loglevel == "verbose")
        esp_log_level_set("*", ESP_LOG_VERBOSE);
    else
        ESP_LOGW(TAG, "invalid loglevel: %s", loglevel.c_str());

    // transmitters
    if(s.HasMember("transmitters"))
        sensors_read_transmitters(s["transmitters"]);
}

static void write_field(const std::string &x, PrettyWriter &w)
{
    w.String(x.c_str());
}

static void write_field(bool x, PrettyWriter &w)
{
    w.Bool(x);
}

static void write_field(float x, PrettyWriter &w)
{
    w.Double(x);
}

static void write_field(int x, PrettyWriter &w)
{
    w.Int(x);
}

static void write_field(OutputSources x, PrettyWriter &w)
{
    w.StartArray();
    for(const auto &entry : output_source_names)
        if(x.mask & unsigned(entry.source)) w.String(entry.name);
    w.EndArray();
}

/* return stringbuffer wtih complete */
static bool exposed_setting(const char *name) {
#ifdef CONFIG_IDF_TARGET_ESP32S3
    if(hardware_is_rgb() && !std::strcmp(name,"contrast"))return false;
#endif
    return true;
}

rapidjson::StringBuffer settings_json(bool include_inactive=false)
{
    // A backup can be written before the LCD catalog is registered. Retain an
    // unresolved legacy selection until its IDs/numbers can be mapped safely.
    bool legacy_pending=false;
    std::string legacy_key, legacy_selection;
#ifdef CONFIG_IDF_TARGET_ESP32S3
    {
        std::lock_guard<std::mutex> guard(dashboard_pages_mutex);
        legacy_pending=!dashboard_pages_ready && pending_selection!=page_selection_kind::none &&
            pending_selection!=page_selection_kind::letters;
        if(legacy_pending) {
            legacy_key=pending_selection==page_selection_kind::legacy_disabled ? "disabled_dashboard_pages" : "enabled_pages";
            legacy_selection=pending_page_selection;
        }
    }
#endif
    rapidjson::StringBuffer s;
    PrettyWriter w(s);
    w.SetMaxDecimalPlaces(6);

    w.StartObject();
    
    w.Key("magic");
    w.String(MAGIC);

#define VISIT_FIELD(type, name, def, ...)            \
        if((include_inactive || exposed_setting(#name)) && \
           strcmp(#name, "signalk_token") && strcmp(#name, "dashboard_navigation_v2") && \
           (!legacy_pending || strcmp(#name, "enabled_dashboard_pages"))) { \
            w.Key(#name);                          \
            write_field(settings.name, w);         \
        }
    SETTINGS_FIELDS(VISIT_FIELD)
#undef VISIT_FIELD

    if(legacy_pending) { w.Key(legacy_key.c_str());w.String(legacy_selection.c_str()); }
#ifdef CONFIG_IDF_TARGET_ESP32S3
    if(legacy_pending) { w.Key("dashboard_navigation_v2");w.Bool(settings.dashboard_navigation_v2); }
#endif

    // transmitters
    w.Key("transmitters");
    sensors_write_transmitters(w, false);
    w.EndObject();

    return s;
}


////////////////////////////////////////////////////////////////////////////////////////


// read a file from disk into settings
static bool settings_load_suffix(std::string suffix="")
{
    rapidjson::Document s;

    // start with default settings
    std::string filename = settings_filename + suffix;
    bool ret = false;
    FILE *f = fopen(filename.c_str(), "rb");
    if(f) {
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        rewind(f);

        std::vector<char> data(n+1);
    
        size_t got = fread(data.data(), n, 1, f);
        fclose(f);
        data[n] = 0;
        
        if (got != 1) return false;
        
        ESP_LOGD(TAG, "READ SETTINGS %ld bytes", n);
        if(s.Parse(data.data()).HasParseError())
            ESP_LOGE(TAG, "settings file '%s' invalid/corrupted, will ignore data", filename.c_str());
        else
            ret = true;

        if(!s.IsObject() || !s.HasMember("magic") || !s["magic"].IsString() || s["magic"].GetString() != std::string(MAGIC)) {
            ret = false;
            ESP_LOGW(TAG, "settings file '%s' magic identifier failed, will ignore data", filename.c_str());
        }
    } else
        ESP_LOGW(TAG, "failed to open '%s' for reading", filename.c_str());

    if(!ret) {
        if(suffix.empty())
            return false;
        s.Parse("{}");
    }

    settings.defaults();
    settings_color_schemes_refresh(false);
    settings_read(s);
    return ret;
}

#ifndef __linux__
static esp_err_t littlefs_mount_format_on_fail(void) {
    esp_vfs_littlefs_conf_t conf = {
        .base_path = "/storage",
        .partition_label = NULL,
        .partition = NULL,
        .format_if_mount_failed = true,
        .read_only = false,
        .dont_mount = false,
        .grow_on_mount = false,
    };

    esp_err_t err = esp_vfs_littlefs_register(&conf);
    ESP_LOGW(TAG, "register returned: %s", esp_err_to_name(err));
    return err;
}

#endif

// delete settings files (they will be replaced by defaults
void settings_reset() {
    std::string filename = settings_filename;
    if(remove(filename.c_str()) != 0) {
        ESP_LOGW(TAG, "failed to remove: %s", filename.c_str());
        perror("why");
    }
    filename += ".bak";
    if(remove(filename.c_str()) != 0)
        ESP_LOGW(TAG, "failed to remove: %s", filename.c_str());

    settings.defaults();

    settings_store();
}

static bool settings_write(const char *cdata, int len, std::string suffix="")
{
    ESP_LOGD(TAG, "WRITE SETTINGS %d bytes", len);
    std::string filename = settings_filename + suffix;
    if(!atomic_file_write(filename,cdata,len)) {
        ESP_LOGE(TAG, "failed to save '%s'; previous file retained", filename.c_str());
        return false;
    }
    return true;
}

static bool settings_store_suffix(std::string suffix="")
{
    ESP_LOGI(TAG, "SETTINGS STORE %s", suffix.c_str());
    // Retain mono calibration in a shared Linux profile even while using RGB;
    // inactive controls are omitted from console/web settings instead.
    rapidjson::StringBuffer s = settings_json(true);
    return settings_write(s.GetString(), s.GetSize(), suffix);
}

void settings_store()
{
    settings_store_suffix();
}

void settings_load()
{
#ifndef __linux__
    ESP_ERROR_CHECK(littlefs_mount_format_on_fail());
#endif
    color_schemes_load();
    settings_color_schemes_refresh(false);
    if (settings_load_suffix())
        settings_store_suffix(".bak");
    else if(!settings_load_suffix(".bak")) {
        ESP_LOGE(TAG, "Unable to parse JSON!");
        settings_reset();
    }

#if 0
    nvs_handle_t version_handle;
    if(nvs_open("version", NVS_READONLY, &version_handle) == ESP_OK) {
        nvs_get_u8(version_handle, "hw_version", &hw_version);
        nvs_close(version_handle);
    }

    ESP_LOGI(TAG, "Hardware Version: %d", hw_version);
    if(hw_version != 1) { // power
        gpio_hold_dis((gpio_num_t)14);
        pinMode(14, OUTPUT);  // 422 power
        digitalWrite(14, 1);  // enable 422 for now?  disable if settings disable it
    }
#endif
}

/////////////////////////////////////////////////////////////////////////
//  Accessors for serial console
/////////////////////////////////////////////////////////////////////////

void settings_color_schemes_refresh(bool persist)
{
    static uint32_t revision;
    const auto current=color_schemes_revision();
    if(current==revision && persist)return;
    revision=current;
    std::string selected=settings.color_scheme;
    settings.color_scheme.choices=color_schemes_names();
    const auto &choices=settings.color_scheme.choices;
    const bool removed=std::find(choices.begin(),choices.end(),selected)==choices.end();
    settings.color_scheme.set(removed?"dark":selected.c_str());
    if(removed && persist)settings_store();
}

static bool settings_parse(rapidjson::Document &doc) {
    rapidjson::StringBuffer s = settings_json();
    if(doc.Parse(s.GetString()).HasParseError()) {
        ESP_LOGE(TAG, "settings_parse fail to parse doc");
        return false;
    }
    return true;
}

std::unordered_set<std::string> settings_keys() {
    std::unordered_set<std::string> keys;
    rapidjson::Document s;
    if(settings_parse(s))
        for (auto& m : s.GetObject())
            keys.insert(m.name.GetString());
    return keys;
}

void settings_list() {
    rapidjson::Document s;
    if(!settings_parse(s))
        return;
    for (auto& m : s.GetObject()) {
        const char* key = m.name.GetString();
        std::string x;
        if(read_field(x, m.value))
            printf("%s %s\n", key, x.c_str());
    }
}

bool settings_get_string(const std::string &key, std::string &result) {
    rapidjson::Document s;
    if(!settings_parse(s))
        return false;

    if(!s.HasMember(key.c_str()))
        return false;

    read_field(result, s[key.c_str()]);
    return true;
}

static bool set_bool(rapidjson::Value& v, const std::string& s) {
    if (s == "true" || s == "1")
        v.SetBool(true);
    else
    if (s == "false" || s == "0")
        v.SetBool(false);
    else
        return false;
    return true;
}

static bool set_int(rapidjson::Value& v, const std::string& s, bool unsign) {
    char* end = nullptr;
    errno = 0;
    int32_t n = std::strtol(s.c_str(), &end, 0); // base 0 handles 0x.. too
    if(n < 0 && unsign)
        return false;
    if (errno != 0 || end == s.c_str() || *end != '\0') return false;
    v.SetInt((int)n);
    return true;
}

static bool set_double(rapidjson::Value& v, const std::string& s) {
    char* end = nullptr;
    errno = 0;
    double d = std::strtod(s.c_str(), &end);
    if (errno != 0 || end == s.c_str() || *end != '\0') return false;
    v.SetDouble(d);
    return true;
}

// s is an object (e.g. doc["settings"])
// key exists already and you want to set it using the existing type
static bool set_by_existing_type(rapidjson::Value& v,
                                 const std::string& value,
                                 rapidjson::Document::AllocatorType& alloc)
{
    if (v.IsBool()) return set_bool(v, value);
    if (v.IsUint()) return set_int(v, value, true);
    if (v.IsInt()) return set_int(v, value, false);
    if (v.IsNumber()) return set_double(v, value);
    if (v.IsString()) {
        v.SetString(value.c_str(), (rapidjson::SizeType)value.size(), alloc);
        return true;
    }
    return false;
}

bool settings_set_value(const std::string &key, const std::string &value) {
    rapidjson::Document s;
    if(!settings_parse(s))
        return false;

    if (!s.IsObject() || !s.HasMember(key.c_str())) {
        ESP_LOGI(TAG, "settings has no key %s", key.c_str());
        return false;
    }

    const unsigned allowed = source_options_mask(key);
    if(allowed) {
        rapidjson::Document list;
        const auto first = value.find_first_not_of(" \t");
        if(first != std::string::npos && value[first] == '[') {
            if(list.Parse(value.c_str()).HasParseError()) return false;
        } else {
            list.SetArray();
            std::string names = value;
            std::replace(names.begin(), names.end(), ',', ' ');
            whitespace_tokenizer words(names);
            std::string name;
            while(words.next(name)) {
                if(name == "none" && list.Empty()) {
                    if(words.next(name)) return false;
                    break;
                }
                rapidjson::Value item;
                item.SetString(name.c_str(), list.GetAllocator());
                list.PushBack(item, list.GetAllocator());
            }
        }
        OutputSources selection;
        if(!read_field(selection, list, allowed)) {
            printf("Allowed sources for %s:", key.c_str());
            for(const auto &name : settings_source_options(key)) printf(" %s", name.c_str());
            printf(" (or none)\n");
            return false;
        }
        s[key.c_str()].CopyFrom(list, s.GetAllocator());
    } else if(!set_by_existing_type(s[key.c_str()], value, s.GetAllocator())) {
        ESP_LOGI(TAG, "settings_set_value failed %s", key.c_str());
        return false;
    }

#ifdef CONFIG_IDF_TARGET_ESP32S3
    if ((key == "usb_host_baud_rate" || key == "rs422_1_baud_rate" || key == "rs422_2_baud_rate") &&
        (!s[key.c_str()].IsInt() || !usb_serial_baud_valid(s[key.c_str()].GetInt())))
        return false;
#endif

#ifdef CONFIG_IDF_TARGET_ESP32S3
    if(key=="enabled_dashboard_pages") {
        std::lock_guard<std::mutex> guard(dashboard_pages_mutex);
        std::set<std::string> letters;
        if(!parse_page_letters(value,letters)) return false;
        if(dashboard_pages_ready && !letters.count("*"))
            for(const auto &letter:letters)
                if(std::find(dashboard_letters.begin(),dashboard_letters.end(),letter)==dashboard_letters.end()) return false;
    }
#endif
    settings_read(s); // put it back in settings

    // now read back into document, validating fields
    if(!settings_parse(s))
        return false;
    
    if (!s.IsObject() || !s.HasMember(key.c_str())) {
        ESP_LOGI(TAG, "settings_set_value 2 no key %s", key.c_str());
        return false;
    }

    std::string str;
    read_field(str, s[key.c_str()]);
    ESP_LOGI(TAG, "setting %s = %s", key.c_str(), str.c_str());

    settings_store(); // write to disk
    return true;
}

bool settings_get_transmitter(const std::string &mac, const std::string &key, std::string &output, std::string *type) {
    rapidjson::StringBuffer s;
    PrettyWriter w(s);
    w.SetMaxDecimalPlaces(6);

    sensors_write_transmitters(w, true);

    if(mac.empty()) {
        output = s.GetString();
        return true;
    }
    
    rapidjson::Document doc;
    if(doc.Parse(s.GetString()).HasParseError() || !doc.IsObject()) {
        ESP_LOGE(TAG, "settings_get_transmitter fail to parse doc");
        return false;
    }

    for (auto& l : doc.GetObject()) {
        if(!l.value.IsObject()) {
            ESP_LOGE(TAG, "field in transmitters not object");
            return false;
        }

        const auto &t = l.value.GetObject();
        if(t.HasMember(mac.c_str())) {
            rapidjson::Value &w = t[mac.c_str()];
            if(key == "")
                return read_field(output, w);
            else {
                if(w.IsObject() && w.HasMember(key.c_str())) {
                    if(type)
                        *type = l.name.GetString();
                    return read_field(output, w[key.c_str()]);
                } else {
                    output = "invalid/corrupted transmitter key object";
                    return false;
                }
            }
        }
    }

    output = "mac not found";
    return false;
}
