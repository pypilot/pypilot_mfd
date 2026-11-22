/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#include "dashboard_display.h"
#include "dashboard_layout.h"
#include "ais.h"
#include <algorithm>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>

namespace {
using Writer = rapidjson::Writer<rapidjson::StringBuffer>;
const char *ranges[] = {"5m", "1h", "1d", "1m", "1y"};

// Sizes are fractions of the page, matching assignments such as pd->w = w/3
// in pageD. Apply them before fitting, independently of the expanding flag.
void dimensions(display &d, const rapidjson::Value &v) {
    if (!v.IsObject()) return;
    d.expanding = v.HasMember("fill") && v["fill"].GetBool();
    if (v.HasMember("width")) d.w = int(page_width * v["width"].GetDouble());
    if (v.HasMember("height")) d.h = int(page_height * v["height"].GetDouble());
}
struct empty_display : display {
    empty_display() { expanding = false; }
    void expand() override { w = h = 0; }
    void render() override {}
};
void rect(Writer &out, const display &d) {
    out.Key("rect"); out.StartArray();
    for (int n : {d.x, d.y, d.w, d.h}) out.Int(n);
    out.EndArray();
    out.Key("expanding"); out.Bool(d.expanding);
}
struct dashboard_node {
    std::unique_ptr<display> view;
    std::string id;
    bool grid = false, empty = false;
    std::vector<dashboard_node> children;

    void resize_grid(const rapidjson::Value &node, const rapidjson::Value &widgets, bool root = false) {
        view->x = view->y = 0;
        view->w = root ? page_width : 0;
        view->h = root ? page_height : 0;
        dimensions(*view, node);
        for (size_t i = 0; i < children.size(); ++i) {
            auto &child = children[i];
            const auto &cell = node["cells"][i];
            if (child.grid) child.resize_grid(cell, widgets);
            else {
                child.view->reset_layout();
                if (!child.empty) {
                    dimensions(*child.view, widgets[child.id.c_str()]);
                    dimensions(*child.view, cell);
                }
            }
        }
    }

    void load_grid(const rapidjson::Value &node, const rapidjson::Value &widgets) {
        grid = true;
        auto &d = static_cast<grid_display &>(*view);
        d.cols = node["cols"].GetInt();
        d.rows = node["rows"].GetInt();
        dimensions(d, node);
        for (const auto &cell : node["cells"].GetArray()) {
            dashboard_node c;
            c.empty = cell.IsNull();
            c.grid = cell.IsObject() && cell.HasMember("cells");
            if (c.empty)
                c.view = std::make_unique<empty_display>();
            else if (c.grid) {
                c.view = std::make_unique<grid_display>();
                c.load_grid(cell, widgets);
            }
            else {
                c.id = cell.IsString() ? cell.GetString() : cell["widget"].GetString();
                const auto &v = widgets[c.id.c_str()];
                const auto *meta = dashboard_measurement_find(v["item"].GetString());
                int range = -1;
                if (v.HasMember("range"))
                    for (int i = 0; i < 5; ++i)
                        if (std::string(v["range"].GetString()) == ranges[i]) range = i;
                if (std::string(v["type"].GetString()) == "ais")
                    range = ais_range_index(v["range_nm"].GetFloat());
                c.view = display_make_widget(v["type"].GetString(), display_item_e(meta->item),
                    v.HasMember("label") ? v["label"].GetString() :
                        meta->item == ROUTE_INFO ? meta->label : "", range,
                    v.HasMember("orientation") && std::string(v["orientation"].GetString()) == "vertical", meta->id,
                    v.HasMember("text_color") ? dashboard_text_color(v["text_color"].GetString()) : TEXT_COLOR);
                dimensions(*c.view, v);
                dimensions(*c.view, cell);
            }
            // Retain empty cells in the native list so row/column positions agree.
            d.add(c.view.get());
            children.push_back(std::move(c));
        }
    }
    void geometry(Writer &out) const {
        if (empty) { out.Null(); return; }
        out.StartObject();
        rect(out, *view);
        if (grid) {
            auto &d = static_cast<grid_display &>(*view);
            out.Key("rows"); out.Int(d.rows); out.Key("cols"); out.Int(d.cols);
            out.Key("cells"); out.StartArray();
            for (const auto &c : children) c.geometry(out);
            out.EndArray();
        } else {
            out.Key("widget"); out.String(id.c_str());
        }
        out.EndObject();
    }
};
} // namespace

struct dashboard_display::implementation {
    std::string aspect;
    dashboard_node root;
    implementation(const rapidjson::Value &definition) {
        float ratio = float(page_width) / std::max(1, page_height);
        aspect = ratio <= .7f ? "portrait" : ratio >= 1.4f ? "landscape" : "square";
        const auto &layouts = definition["layouts"];
        auto layout = layouts.FindMember(aspect.c_str());
        if (layout == layouts.MemberEnd()) {
            layout = layouts.MemberBegin();
            while (layout != layouts.MemberEnd()) {
                std::string key = layout->name.GetString();
                if (key == "portrait" || key == "square" || key == "landscape") break;
                ++layout;
            }
        }
        aspect = layout->name.GetString();
        root.view = std::make_unique<page>(definition["name"].GetString());
        root.load_grid(layout->value, definition["widgets"]);
    }
};
dashboard_display::dashboard_display(const rapidjson::Value &definition)
    : id(definition["id"].GetString()), builtin(dashboard_builtin_page(definition)),
      impl(std::make_unique<implementation>(definition)) {}
dashboard_display::~dashboard_display() = default;
page &dashboard_display::view() const {
    return static_cast<page &>(*impl->root.view);
}
void dashboard_display::refit(const rapidjson::Value &definition) {
    impl->root.resize_grid(definition["layouts"][impl->aspect.c_str()], definition["widgets"], true);
    view().fit();
}
std::string dashboard_display::geometry() const {
    rapidjson::StringBuffer buffer;
    Writer out(buffer);
    out.StartObject();
    out.Key("id"); out.String(id.c_str()); out.Key("name"); out.String(view().description.c_str());
    out.Key("aspect"); out.String(impl->aspect.c_str()); out.Key("grid");
    impl->root.geometry(out);
    out.EndObject();
    return buffer.GetString();
}
