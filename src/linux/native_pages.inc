/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
// Included after the native widget/page classes in display.cpp, on Linux only.
// Capture constructors before fitting changes their requested sizes. This keeps
// reference layouts exportable without adding serialization to the ESP widgets.
namespace {
rapidjson::Document native_page_definitions;
using NativeValue = rapidjson::Value;
using NativeAllocator = rapidjson::Document::AllocatorType;
NativeValue native_string(const std::string &s, NativeAllocator &a) {
    return NativeValue(s.c_str(),rapidjson::SizeType(s.size()),a);
}
const dashboard_measurement *native_measurement(display_item_e item) {
    for (size_t i=0;i<dashboard_measurement_count;++i)
        if (dashboard_measurements[i].item==item) return &dashboard_measurements[i];
    throw std::runtime_error("Native widget has no dashboard measurement");
}
std::string native_route_field(const std::string &label) {
    if (label=="XTE") return "route_xte";
    if (label=="BRG") return "route_bearing";
    if (label=="VMG") return "route_vmg";
    if (label=="RNG") return "route_range";
    if (label=="TTG") return "route_ttg";
    throw std::runtime_error("Unknown native route field: "+label);
}
NativeValue native_widget(display *d, NativeAllocator &a, std::string &base) {
    auto *item=dynamic_cast<display_item *>(d);
    if (!item) throw std::runtime_error("Unrecognized native widget");
    std::string type,field,label;
    NativeValue result(rapidjson::kObjectType);
    const char *ranges[]={"5m","1h","1d","1m","1y"};
    if (auto *ais=dynamic_cast<ais_ships_display *>(d)) {
        type="ais";field="ais";label=ais->label;
        result.AddMember("range_nm",ais->plot_range(),a);
    } else if (dynamic_cast<gps_wind_display *>(d)) { type="gps_wind";field="gps_heading"; }
    else if (dynamic_cast<route_display *>(d)) { type="route";field="route_course"; }
    else if (auto *pilot=dynamic_cast<pypilot_text_display *>(d)) {
        type="pypilot";label=pilot->getLabel();
        for (size_t i=0;i<pypilot_display_field_count;++i)
            if (pilot->key==pypilot_display_fields[i].key) field=pypilot_display_fields[i].id;
        if (field.empty()) throw std::runtime_error("Unknown native pypilot field: "+pilot->key);
    } else if (auto *history=dynamic_cast<history_display *>(d)) {
        type="history";field=native_measurement(item->item)->id;label=history->text.getLabel();
        result.AddMember("range",NativeValue(ranges[std::max(0,history->range_index)],a),a);
        result.AddMember("orientation",NativeValue(history->vertical?"vertical":"horizontal",a),a);
    } else if (auto *stats=dynamic_cast<stat_display *>(d)) {
        type="stats";field=native_measurement(item->item)->id;
        label=stats->label.empty()?display_get_item_label(item->item):stats->label;
        result.AddMember("range",NativeValue(ranges[std::max(0,stats->range)],a),a);
    } else if (auto *dial=dynamic_cast<gauge *>(d)) {
        type=dynamic_cast<wind_direction_gauge *>(d)?"wind":"gauge";
        field=native_measurement(item->item)->id;label=dial->text.getLabel();
    } else if (auto *text=dynamic_cast<text_display *>(d)) {
        type="numeric";label=text->getLabel();
        field=item->item==ROUTE_INFO?native_route_field(label):native_measurement(item->item)->id;
    } else throw std::runtime_error("Unrecognized native display item");
    base=(type=="ais" || type=="route" || type=="gps_wind")?type:
         type=="pypilot"?field:type+"_"+field;
    result.AddMember("type",native_string(type,a),a);
    result.AddMember("item",native_string(field,a),a);
    // The widget's native default supplies its label. Keep only real overrides.
    if (!label.empty() && label != dashboard_default_label(result)) result.AddMember("label",native_string(label,a),a);
    return result;
}
double native_fraction(int value,int total) {
    // Recover simple fractions after integer sizing (e.g. 2/5 is 102 pixels
    // on mono and 320 on RGB), so both exports keep the same 0.4 override.
    for (int divisor=2;divisor<=16;++divisor)
        for(int numerator=1;numerator<divisor;++numerator)
            if(value==total*numerator/divisor)return double(numerator)/divisor;
    return double(value)/total;
}
NativeValue native_node(display *d, NativeValue &widgets, NativeAllocator &a,
                        std::map<std::string,int> &counts, bool root=false) {
    NativeValue node(rapidjson::kObjectType);
    if (d->expanding) node.AddMember("fill",true,a);
    if (!root) {
        if (d->w) node.AddMember("width",native_fraction(d->w,page_width),a);
        if (d->h) node.AddMember("height",native_fraction(d->h,page_height),a);
    }
    if (auto *grid=dynamic_cast<grid_display *>(d)) {
        int cols=grid->cols<0?std::max(1,int(grid->items.size())):grid->cols;
        int rows=grid->rows<0?(grid->items.size()+cols-1)/cols:grid->rows;
        node.AddMember("rows",rows,a);node.AddMember("cols",cols,a);
        NativeValue cells(rapidjson::kArrayType);
        for (auto *child:grid->items) cells.PushBack(native_node(child,widgets,a,counts),a);
        while (int(cells.Size())<rows*cols) cells.PushBack(NativeValue(),a);
        node.AddMember("cells",cells,a);
    } else {
        std::string id;auto widget=native_widget(d,a,id);
        int count=++counts[id];if(count>1)id+="_"+std::to_string(count);
        widgets.AddMember(native_string(id,a),widget,a);
        node.AddMember("widget",native_string(id,a),a);
    }
    return node;
}
void reset_native_pages() {
    native_page_definitions.SetObject();auto &a=native_page_definitions.GetAllocator();
    native_page_definitions.AddMember("version",2,a);
    native_page_definitions.AddMember("pages",NativeValue(rapidjson::kArrayType),a);
}
void capture_native_page(page *p,char letter) {
    if (host_options.native_export.empty()) return;
    auto &a=native_page_definitions.GetAllocator();
    NativeValue widgets(rapidjson::kObjectType),definition(rapidjson::kObjectType),layouts(rapidjson::kObjectType);
    std::map<std::string,int> counts;
    auto grid=native_node(p,widgets,a,counts,true);
    layouts.AddMember(NativeValue(native_square_layout()?"square":landscape?"landscape":"portrait",a),grid,a);
    definition.AddMember("id",native_string("display_"+std::string(1,char(letter-'A'+'a')),a),a);
    definition.AddMember("name",native_string(p->description.substr(0,p->description.find_last_not_of(" \t\r\n")+1),a),a);
    definition.AddMember("widgets",widgets,a);definition.AddMember("layouts",layouts,a);
    native_page_definitions["pages"].PushBack(definition,a);
}
}
std::string display_builtin_layouts() {
    rapidjson::StringBuffer b;rapidjson::Writer<rapidjson::StringBuffer> w(b);
    native_page_definitions.Accept(w);return b.GetString();
}
