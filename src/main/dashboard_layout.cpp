/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#include "dashboard_layout.h"
#include "settings.h"
#include "display.h"
#include "ais.h"
#include "display_fields.h"
#include "dashboard_builtin_data.h"
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>
#include <cstdio>
#include <cstring>
#include <set>
#include <map>
#include <vector>
#include <unistd.h>
#include <atomic>
#include <mutex>

const dashboard_measurement dashboard_measurements[] = {
    {"wind_speed", "Apparent Wind Speed", "kn", WIND_SPEED, 1, 1, false, true},
    {"wind_angle", "Apparent Wind Angle", "°", WIND_ANGLE, 0, 1, true, true},
    {"true_wind_speed", "True Wind Speed", "kn", TRUE_WIND_SPEED, 1, 1, false, true},
    {"true_wind_angle", "True Wind Angle", "°", TRUE_WIND_ANGLE, 0, 1, true, true},
    {"gps_speed", "Speed Over Ground", "kn", GPS_SPEED, 1, 1, false, true},
    {"gps_heading", "Course Over Ground", "°", GPS_HEADING, 0, 1, true, true},
    {"latitude", "Latitude", "°", LATITUDE, 5, 1, false, false},
    {"longitude", "Longitude", "°", LONGITUDE, 5, 1, false, false},
    {"pressure", "Barometric Pressure", "hPa", BAROMETRIC_PRESSURE, 1, 1000, false, true},
    {"air_temperature", "Air Temperature", "°C", AIR_TEMPERATURE, 1, 1, false, true},
    {"humidity", "Relative Humidity", "%", RELATIVE_HUMIDITY, 1, 1, false, true},
    {"air_quality", "Air Quality", "", AIR_QUALITY, 0, 1, false, true},
    {"battery_voltage", "Battery Voltage", "V", BATTERY_VOLTAGE, 2, 1, false, true},
    {"water_speed", "Speed Through Water", "kn", WATER_SPEED, 1, 1, false, true},
    {"water_temperature", "Water Temperature", "°C", WATER_TEMPERATURE, 1, 1, false, true},
    {"depth", "Depth", "m", DEPTH, 1, 1, false, true},
    {"heading", "Compass Heading", "°", COMPASS_HEADING, 0, 1, true, true},
    {"pitch", "Pitch", "°", PITCH, 1, 1, false, true},
    {"heel", "Heel", "°", HEEL, 1, 1, false, true},
    {"rate_of_turn", "Rate of Turn", "°/s", RATE_OF_TURN, 1, 1, false, true},
    {"rudder", "Rudder Angle", "°", RUDDER_ANGLE, 1, 1, false, true},
    {"ais", "AIS targets", "", AIS_DATA, 0, 1, false, false},
    {"time", "Time", "", TIME, 3, 1, false, false},
    {"route_course", "Route Course", "°", ROUTE_INFO, 1, 1, true, false},
    {"route_xte", "XTE", "nmi", ROUTE_INFO, 1, 1, false, false},
    {"route_bearing", "BRG", "°", ROUTE_INFO, 0, 1, true, false},
    {"route_vmg", "VMG", "kn", ROUTE_INFO, 0, 1, false, false},
    {"route_range", "RNG", "nmi", ROUTE_INFO, 2, 1, false, false},
    {"route_ttg", "TTG", "", ROUTE_INFO, 0, 1, false, false},
    {"pypilot_heading", "pypilot Heading", "°", PYPILOT, 0, 1, true, false},
    {"pypilot_command", "pypilot Command", "°", PYPILOT, 0, 1, true, false},
    {"pypilot_mode", "pypilot Mode", "", PYPILOT, 0, 1, false, false},
    {"pypilot_profile", "pypilot Profile", "", PYPILOT, 0, 1, false, false},
    {"pypilot_runtime", "pypilot Runtime", "", PYPILOT, 1, 1, false, false},
    {"pypilot_watts", "pypilot Power", "W", PYPILOT, 1, 1, false, false},
    {"pypilot_amp_hours", "pypilot Amp Hours", "Ah", PYPILOT, 1, 1, false, false},
    {"pypilot_rudder", "pypilot Rudder", "°", PYPILOT, 1, 1, false, false},
    {"pypilot_voltage", "pypilot Voltage", "V", PYPILOT, 1, 1, false, false},
    {"pypilot_motor_temp", "pypilot Motor Temperature", "°C", PYPILOT, 1, 1, false, false},
    {"pypilot_controller_temp", "pypilot Controller Temperature", "°C", PYPILOT, 1, 1, false, false}};
const size_t dashboard_measurement_count =
    sizeof(dashboard_measurements) / sizeof(*dashboard_measurements);
const dashboard_measurement *dashboard_measurement_find(const std::string &id)
{
    for (const auto &m : dashboard_measurements)
        if (id == m.id)
            return &m;
    return nullptr;
}

bool dashboard_widget_allowed(const std::string &type, const dashboard_measurement &m)
{
    if (m.item == AIS_DATA) return type == "ais";
    if (m.item == PYPILOT) return type == "pypilot";
    if (m.item == TIME) return type == "numeric";
    if (m.item == ROUTE_INFO) return type == "numeric" || (type == "route" && std::string(m.id) == "route_course");
    if (type == "gps_wind") return m.item == GPS_HEADING;
    if (type == "wind") return m.item == WIND_ANGLE || m.item == TRUE_WIND_ANGLE;
    if (type == "heel") return m.item == HEEL;
    if (type == "history" || type == "stats") return m.history;
    return type == "numeric" || type == "gauge";
}

std::string dashboard_default_layout()
{
    return {reinterpret_cast<const char *>(asset_dashboard_presets_json),
            sizeof(asset_dashboard_presets_json)};
}

static bool builtin_id(const std::string &id)
{
    return id.size()==9 && id.compare(0,8,"display_")==0 && id[8]>='a' && id[8]<='z';
}

std::string dashboard_builtin_page(const rapidjson::Value &page)
{
    // The original starter Sailing page is now the built-in Z. Keep its saved
    // ID so selected/disabled state and any edited layouts survive the change.
    if (page["id"] == "sailing" && page["name"] == "Sailing" &&
        (!page.HasMember("builtin") || page["builtin"] == "")) return "display_z";
    if (page.HasMember("builtin")) return {page["builtin"].GetString(),page["builtin"].GetStringLength()};
    const std::string id=page["id"].GetString();
    if (builtin_id(id)) return id;
    // Preserve the identities of the earlier A-Y comparison pages. Once saved,
    // the explicit marker keeps subsequent renames from making them custom.
    const std::string name(page["name"].GetString(),page["name"].GetStringLength());
    for (const std::string prefix : {"Dashboard", "Dashboard ", "Display", "Display "})
        if (name.size()==prefix.size()+1 && name.compare(0,prefix.size(),prefix)==0 &&
            name.back()>='A' && name.back()<='Z')
            return "display_"+std::string(1,char(name.back()-'A'+'a'));
    return "";
}

std::vector<std::string> dashboard_page_letters(const rapidjson::Value &pages)
{
    std::vector<std::string> letters;
    std::set<std::string> used;
    unsigned custom = 26;
    for (const auto &page : pages.GetArray()) {
        auto builtin = dashboard_builtin_page(page);
        std::string letter = builtin.empty() ? "" : std::string(1, char(builtin.back()-'a'+'A'));
        if (letter.empty() || !used.insert(letter).second) {
            unsigned n = ++custom;
            letter.clear();
            while (n) { --n; letter.insert(letter.begin(), char('A'+n%26)); n /= 26; }
        }
        letters.push_back(letter);
    }
    return letters;
}

color_e dashboard_text_color(const std::string &name)
{
    static const char *names[] = {"white", "red", "green", "blue", "cyan", "magenta", "yellow", "grey", "orange", "black"};
    static_assert(sizeof(names)/sizeof(*names) == COLOR_COUNT);
    for (int i=0; i<COLOR_COUNT; ++i) if (name==names[i]) return color_e(i);
    return COLOR_COUNT;
}

std::string dashboard_default_label(const rapidjson::Value &widget)
{
    if (!widget.HasMember("item") || !widget["item"].IsString()) return "";
    const auto *meta = dashboard_measurement_find(widget["item"].GetString());
    if (!meta) return "";
    if (const auto *field = display_pypilot_field(meta->id)) return field->label;
    if (meta->item == ROUTE_INFO) return meta->label;
    if (meta->item == AIS_DATA) return "AIS";
    return display_get_item_label(display_item_e(meta->item));
}

static void shorten_widget_ids(rapidjson::Value &page, rapidjson::Document::AllocatorType &allocator)
{
    auto compact_id = [](const std::string &id) {
        if(id.size()<2 || id.size()>3 || id[0]!='w') return false;
        if(id.size()==3 && id[1]=='0') return false;
        unsigned number=0;
        for(size_t i=1;i<id.size();++i) {
            if(id[i]<'0' || id[i]>'9') return false;
            number=number*10+id[i]-'0';
        }
        return number<32;
    };
    auto &widgets=page["widgets"];
    std::set<std::string> used;
    for(const auto &widget:widgets.GetObject())
        if(compact_id(widget.name.GetString())) used.insert(widget.name.GetString());
    std::map<std::string,std::string> renamed;
    unsigned next=0;
    for(auto &widget:widgets.GetObject()) {
        const std::string old=widget.name.GetString();
        if(compact_id(old)) continue; // Keep IDs stable when widgets are deleted/added.
        std::string id;
        do { id="w"+std::to_string(next++); } while(used.count(id));
        used.insert(id);renamed[old]=id;
        widget.name.SetString(id.c_str(),allocator);
    }
    if(renamed.empty()) return;
    std::vector<rapidjson::Value *> nodes;
    for(auto &layout:page["layouts"].GetObject())
        if(layout.value.IsObject()) nodes.push_back(&layout.value);
    while(!nodes.empty()) {
        auto &node=*nodes.back();nodes.pop_back();
        rapidjson::Value *id=node.IsString() ? &node :
            node.IsObject() && node.HasMember("widget") && node["widget"].IsString() ? &node["widget"] : nullptr;
        if(id) {
            auto found=renamed.find(id->GetString());
            if(found!=renamed.end()) id->SetString(found->second.c_str(),allocator);
        } else if(node.IsObject() && node.HasMember("cells") && node["cells"].IsArray())
            for(auto &cell:node["cells"].GetArray()) nodes.push_back(&cell);
    }
}

bool dashboard_normalize_layout(rapidjson::Value &config, rapidjson::Document::AllocatorType &allocator,
                                std::string &error)
{
    // Bound the walk before validation too: incoming optional fields may be
    // null, but deeply nested input must never recurse through the ESP stack.
    std::vector<std::pair<rapidjson::Value *, unsigned>> pending{{&config, 0}};
    unsigned visited = 0;
    while (!pending.empty()) {
        auto [v, depth] = pending.back(); pending.pop_back();
        if (depth > 20 || ++visited > 8192) { error="Dashboard is too deeply nested or too large"; return false; }
        if (v->IsObject()) {
            for (auto member=v->MemberBegin(); member!=v->MemberEnd();) {
                if (member->value.IsNull() || (member->name=="label" && member->value==""))
                    member=v->EraseMember(member);
                else ++member;
            }
            if (v->HasMember("type") && v->HasMember("item")) {
                if (v->HasMember("label") && (*v)["label"].IsString() &&
                    (*v)["label"] == dashboard_default_label(*v).c_str()) v->RemoveMember("label");
                if (v->HasMember("text_color") && (*v)["text_color"]=="white") v->RemoveMember("text_color");
            }
            // Add pointers only after erasing members; removal can move them.
            for (auto &member : v->GetObject()) pending.push_back({&member.value, depth+1});
        } else if (v->IsArray())
            for (auto &element : v->GetArray()) pending.push_back({&element, depth+1});
    }
    if (!dashboard_validate_layout(config,error)) return false;
    const bool legacy = config["version"].GetInt()==1;
    // Store expansion on each grid/placement, with omission meaning false.
    // Resolve shared widget defaults before removing them: a false placement
    // overriding a true widget default must not turn true when compacted.
    for (auto &page : config["pages"].GetArray()) {
        auto &widgets = page["widgets"];
        std::vector<rapidjson::Value *> nodes;
        for (const char *aspect : {"portrait", "square", "landscape"})
            if (page["layouts"].HasMember(aspect)) nodes.push_back(&page["layouts"][aspect]);
        while (!nodes.empty()) {
            auto &node = *nodes.back(); nodes.pop_back();
            if (node.IsNull()) continue;
            bool fill = false;
            if (node.IsObject() && node.HasMember("cells")) {
                fill = legacy;
            } else {
                const auto &id = node.IsString() ? node : node["widget"];
                const auto &widget = widgets[id.GetString()];
                if (legacy) {
                    const std::string type = widget["type"].GetString();
                    if (type=="pypilot") {
                        const auto *field = display_pypilot_field(widget["item"].GetString());
                        fill = field && field->expanding;
                    } else fill = type!="numeric" && type!="stats";
                }
                if (widget.HasMember("fill")) fill = widget["fill"].GetBool();
            }
            if (node.IsObject() && node.HasMember("fill")) fill = node["fill"].GetBool();
            if (fill) {
                if (node.IsString()) {
                    rapidjson::Value id; id.Swap(node);
                    node.SetObject();node.AddMember("widget",id,allocator);
                }
                if (!node.HasMember("fill")) node.AddMember("fill",true,allocator);
            } else if (node.IsObject()) node.RemoveMember("fill");
            if (node.IsObject() && node.HasMember("cells"))
                for (auto &cell : node["cells"].GetArray()) nodes.push_back(&cell);
        }
        for (auto &widget : widgets.GetObject()) widget.value.RemoveMember("fill");
        shorten_widget_ids(page,allocator);
    }
    config["version"].SetInt(2);
    return true;
}

namespace
{
std::mutex storage_mutex;
std::atomic<unsigned> layout_revision{1};
#ifdef __linux__
const char *filename = "dashboard.json";
#else
const char *filename = "/storage/dashboard.json";
#endif

// Update only the old generated labels, keeping widget edits, IDs, ordering
// and deliberately renamed pages. The next dashboard Save persists this.
bool migrate_page_names(rapidjson::Document &config)
{
    bool changed = false;
    rapidjson::Document defaults;
    auto presets = [&]() -> const rapidjson::Value & {
        if (defaults.IsNull()) defaults.Parse(dashboard_default_layout().c_str());
        return defaults["pages"];
    };
    auto &allocator = config.GetAllocator();
    std::set<std::string> builtins, ids;
    for (auto &page : config["pages"].GetArray()) {
        ids.insert(page["id"].GetString());
        const auto builtin = dashboard_builtin_page(page);
        if (builtin.empty()) continue;
        builtins.insert(builtin);
        const char letter = char(builtin.back()-'a'+'A');
        const std::string name = page["name"].GetString();
        const bool generated = name == "Display "+std::string(1,letter) ||
            name == "Display"+std::string(1,letter) || name == "Dashboard"+std::string(1,letter) ||
            name == "Dashboard "+std::string(1,letter);
        if (generated || (page["id"] == "sailing" &&
            (!page.HasMember("builtin") || page["builtin"] != builtin.c_str()))) {
            // Some early DashboardA-D pages had random IDs; record their
            // built-in identity before replacing the name used to recognize it.
            rapidjson::Value marker(builtin.c_str(), allocator);
            if (page.HasMember("builtin")) page["builtin"] = std::move(marker);
            else page.AddMember("builtin", marker, allocator);
            if (generated)
                for (const auto &preset : presets().GetArray())
                    if (preset["id"] == builtin.c_str()) page["name"].CopyFrom(preset["name"], allocator);
            changed = true;
        }
    }
    if (builtins.size()==25 && !builtins.count("display_z") && !ids.count("display_z") &&
        config["pages"].Size()<dashboard_max_pages) {
        rapidjson::Value sailing;
        sailing.CopyFrom(presets()[25], allocator);
        config["pages"].PushBack(sailing, allocator);
        changed = true;
    }
    return changed;
}
bool identifier(const rapidjson::Value &v)
{
    if (!v.IsString() || !v.GetStringLength() || v.GetStringLength() > 40)
        return false;
    for (unsigned i = 0; i < v.GetStringLength(); ++i) {
        char c = v.GetString()[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
              c == '-'))
            return false;
    }
    return true;
}
bool dimensions(const rapidjson::Value &v)
{
    if (v.HasMember("fill") && !v["fill"].IsBool()) return false;
    for (const char *key : {"width", "height"})
        if (v.HasMember(key) && (!v[key].IsNumber() || v[key].GetDouble() <= 0 ||
                                 v[key].GetDouble() > 1)) return false;
    return true;
}
bool grid(const rapidjson::Value &v, const rapidjson::Value &widgets, std::set<std::string> &used,
          int depth, int &nodes)
{
    if (++nodes > 192 || depth > 6 || !v.IsObject() || !dimensions(v))
        return false;
    for (const char *k : {"rows", "cols"})
        if (!v.HasMember(k) || !v[k].IsInt() || v[k].GetInt() < 1 || v[k].GetInt() > 12)
            return false;
    int count = v["rows"].GetInt() * v["cols"].GetInt();
    if (count > 64 || !v.HasMember("cells") || !v["cells"].IsArray() || int(v["cells"].Size()) != count)
        return false;
    for (const auto &cell : v["cells"].GetArray()) {
        if (cell.IsNull())
            continue;
        if (cell.IsString() || (cell.IsObject() && cell.HasMember("widget"))) {
            if (cell.IsObject() && (cell.HasMember("cells") || !dimensions(cell))) return false;
            const auto &id = cell.IsString() ? cell : cell["widget"];
            if (!id.IsString() || !widgets.HasMember(id.GetString()) || !used.insert(id.GetString()).second)
                return false;
        } else if (!grid(cell, widgets, used, depth + 1, nodes))
            return false;
    }
    return true;
}
} // namespace
bool dashboard_validate_layout(const rapidjson::Value &c, std::string &error)
{
    error = "Invalid dashboard: expected version 1 or 2, 1–32 pages, valid widgets and bounded grids";
    // Bound unknown extension fields too, before the JSON writer or browser
    // recursively walks them. Parse iteratively so malformed input cannot use
    // the firmware task's small stack just by nesting JSON arrays.
    std::vector<std::pair<const rapidjson::Value *, unsigned>> pending{{&c, 0}};
    unsigned visited = 0;
    while (!pending.empty()) {
        auto entry = pending.back();
        pending.pop_back();
        if (entry.second > 20 || ++visited > 8192)
            return false;
        const auto &v = *entry.first;
        if (v.IsObject())
            for (const auto &m : v.GetObject())
                pending.push_back({&m.value, entry.second + 1});
        if (v.IsArray())
            for (const auto &a : v.GetArray())
                pending.push_back({&a, entry.second + 1});
    }

    if (!c.IsObject() || !c.HasMember("version") || !c["version"].IsInt() ||
        (c["version"].GetInt() != 1 && c["version"].GetInt() != 2) || !c.HasMember("pages") || !c["pages"].IsArray() ||
        c["pages"].Empty() || c["pages"].Size() > dashboard_max_pages)
        return false;
    std::set<std::string> ids;
    for (const auto &p : c["pages"].GetArray()) {
        if (!p.IsObject() || !p.HasMember("id") || !identifier(p["id"]) ||
            !ids.insert(p["id"].GetString()).second || !p.HasMember("name") || !p["name"].IsString() ||
            !p["name"].GetStringLength() || p["name"].GetStringLength() > 80 ||
            !p.HasMember("widgets") || !p["widgets"].IsObject() || p["widgets"].MemberCount() > 32 ||
            !p.HasMember("layouts") || !p["layouts"].IsObject())
            return false;
        if (p.HasMember("builtin") && (!p["builtin"].IsString() ||
            (p["builtin"].GetStringLength() && !builtin_id({p["builtin"].GetString(),p["builtin"].GetStringLength()}))))
            return false;
        for (const auto &w : p["widgets"].GetObject()) {
            const auto &v = w.value;
            if (!identifier(w.name) || !v.IsObject() || !v.HasMember("type") || !v["type"].IsString() ||
                !v.HasMember("item") || !v["item"].IsString())
                return false;
            std::string type = v["type"].GetString();
            const auto *m = dashboard_measurement_find(v["item"].GetString());
            if (!m || !dashboard_widget_allowed(type,*m)) return false;
            if (v.HasMember("text_color") &&
                ((type!="numeric" && type!="pypilot") || !v["text_color"].IsString() ||
                 dashboard_text_color(v["text_color"].GetString())==COLOR_COUNT)) return false;
            if (type == "ais" && (!v.HasMember("range_nm") || !v["range_nm"].IsNumber() ||
                                  ais_range_index(v["range_nm"].GetFloat()) < 0)) return false;
            if (!dimensions(v))
                return false;
            if (v.HasMember("label") && (!v["label"].IsString() || v["label"].GetStringLength() > 80))
                return false;
            if (type == "history" || type == "stats") {
                if (!m->history || !v.HasMember("range") || !v["range"].IsString())
                    return false;
                std::string range = v["range"].GetString();
                if (range != "5m" && range != "1h" && range != "1d" && range != "1m" && range != "1y")
                    return false;
            }
            if (v.HasMember("orientation") &&
                (!v["orientation"].IsString() ||
                 (std::strcmp(v["orientation"].GetString(), "horizontal") &&
                  std::strcmp(v["orientation"].GetString(), "vertical"))))
                return false;
        }
        bool any = false;
        for (const char *aspect : {"portrait", "square", "landscape"}) {
            if (!p["layouts"].HasMember(aspect))
                continue;
            any = true;
            int nodes = 0;
            std::set<std::string> used;
            if (!grid(p["layouts"][aspect], p["widgets"], used, 0, nodes))
                return false;
        }
        if (!any)
            return false;
    }
    error.clear();
    return true;
}
unsigned dashboard_layout_revision() { return layout_revision.load(); }

std::string dashboard_load_layout(unsigned *revision)
{
    std::lock_guard<std::mutex> guard(storage_mutex);
    if (revision) *revision = layout_revision.load();
    FILE *f = std::fopen(filename, "rb");
    if (f) {
        std::string json;
        char buf[2048];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, f)) && json.size() + n <= dashboard_max_bytes)
            json.append(buf, n);
        bool ok = std::feof(f) && !std::ferror(f);
        std::fclose(f);
        rapidjson::Document d;
        std::string error;
        if (ok &&
            !d.Parse<rapidjson::kParseIterativeFlag | rapidjson::kParseValidateEncodingFlag>(
                  json.c_str())
                 .HasParseError() &&
            dashboard_normalize_layout(d, d.GetAllocator(), error)) {
            migrate_page_names(d);
            rapidjson::StringBuffer buffer;
            rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
            d.Accept(writer);
            return buffer.GetString();
        }
    }
    return dashboard_default_layout();
}
bool dashboard_store_layout(rapidjson::Value &config, rapidjson::Document::AllocatorType &allocator, std::string &error,
                            unsigned expected_revision, unsigned *stored_revision)
{
    if (!dashboard_normalize_layout(config,allocator,error)) return false;
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
    config.Accept(writer);
    if (buffer.GetSize()>dashboard_max_bytes) { error="Dashboard exceeds storage limit"; return false; }
    std::lock_guard<std::mutex> guard(storage_mutex);
    if (expected_revision && expected_revision!=layout_revision.load()) {
        error="Dashboard changed; reload before editing"; return false;
    }
    const std::string temporary = std::string(filename) + ".tmp";
    FILE *file = std::fopen(temporary.c_str(), "wb");
    if (!file) { error = "Could not open dashboard storage"; return false; }
    bool ok = std::fwrite(buffer.GetString(), 1, buffer.GetSize(), file) == buffer.GetSize();
    if (std::fflush(file)) ok = false;
#ifdef __linux__
    if (ok && fsync(fileno(file))) ok = false;
#endif
    if (std::fclose(file)) ok = false;
    if (ok && !std::rename(temporary.c_str(), filename)) {
        const unsigned revision = ++layout_revision;
        if (stored_revision) *stored_revision = revision;
        return true;
    }
    std::remove(temporary.c_str());
    error = "Could not save dashboard";
    return false;
}

bool dashboard_edit_page(const std::string &selector, bool remove, std::string &result, std::string &error)
{
    unsigned revision;
    rapidjson::Document config;
    config.Parse<rapidjson::kParseIterativeFlag>(dashboard_load_layout(&revision).c_str());
    const auto letters = dashboard_page_letters(config["pages"]);
    std::string letter = selector;
    for (auto &c : letter) if (c>='a' && c<='z') c -= 'a'-'A';
    int index = -1;
    for (size_t i=0; i<letters.size(); ++i) if (letters[i]==letter) index=i;
    if (index<0)
        for (unsigned i=0; i<config["pages"].Size(); ++i)
            if (config["pages"][i]["id"]==selector.c_str()) index=i;
    if (index<0) { error="Unknown dashboard page"; return false; }
    auto &page = config["pages"][index];
    const std::string id = page["id"].GetString(), builtin = dashboard_builtin_page(page);
    std::string name = page["name"].GetString();
    if (remove) {
        if (!builtin.empty()) { error="Built-in pages can be restored or disabled, not deleted"; return false; }
        if (config["pages"].Size()==1) { error="Cannot delete the last dashboard page"; return false; }
        config["pages"].Erase(config["pages"].Begin()+index);
    } else {
        if (builtin.empty()) { error="Only built-in pages have defaults to restore"; return false; }
        rapidjson::Document defaults;
        defaults.Parse(dashboard_default_layout().c_str());
        for (const auto &preset : defaults["pages"].GetArray()) if (preset["id"]==builtin.c_str()) {
            auto &allocator = config.GetAllocator();
            page.CopyFrom(preset, allocator);
            page["id"].SetString(id.c_str(), allocator);
            page.AddMember("builtin", rapidjson::Value(builtin.c_str(),allocator), allocator);
            name=page["name"].GetString();
            break;
        }
    }
    if (!dashboard_store_layout(config,config.GetAllocator(),error,revision)) return false;
    result=std::string(remove ? "Deleted " : "Restored ")+letters[index]+" "+name;
    return true;
}
