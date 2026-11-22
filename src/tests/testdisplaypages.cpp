/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
// Link the normal Linux application objects, replacing only its entry point
// and pypilot transport. Widgets, grids, history, keys and drawing are real.
#include "platform.h"
#include "display.h"
#include "draw.h"
#include "history.h"
#include "ais.h"
#include "utils.h"
#include "web_dashboard.h"
#include <cassert>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <vector>
#include <tuple>
#include <cstdlib>
#include <rapidjson/document.h>

extern "C" void app_main();
extern uint8_t *framebuffer;
static bool fixed_time;
static bool autopilot_enabled=false;
extern "C" int64_t __real_esp_timer_get_time();
extern "C" int64_t __wrap_esp_timer_get_time() { return fixed_time ? 10000000 : __real_esp_timer_get_time(); }
static int64_t history_seconds=1000;
static bool read_history(void *,uint32_t,uint8_t *,size_t) { return false; }
static bool write_history(void *,uint32_t,const uint8_t *,size_t) { return false; }
static int64_t clock_history(void *) { return history_seconds; }
static bool retained_history(void *) { return false; }
void pypilot_client_poll() {}
void pypilot_client_strobe() {}
void pypilot_watch(std::string) {}
std::string pypilot_client_value(std::string key,int digits) {
    if (key=="ap.enabled") return autopilot_enabled?"true":"false";
    static const std::map<std::string,std::string> strings={
        {"ap.enabled","false"},{"ap.mode","compass"},{"profile","default"}};
    if (auto i=strings.find(key);i!=strings.end()) return i->second;
    static const std::map<std::string,float> numbers={
        {"ap.heading",123.4},{"ap.heading_command",126},{"ap.runtime",1234},
        {"servo.watts",8.5},{"servo.amp_hours",.3},{"rudder.angle",5.2},
        {"servo.voltage",12.7},{"servo.motor_temp",31},{"servo.controller_temp",27}};
    if (auto i=numbers.find(key);i!=numbers.end()) return float_to_str(i->second,digits);
    return "N/A";
}

static void fixture() {
    fixed_time=true;
    // A full five-minute plot, frozen while the native/JSON pages are compared.
    for (int second=0;second<=240;++second) {
        history_seconds=1000+second;
        for (auto [item,base,amplitude] : std::vector<std::tuple<display_item_e,float,float>>{
            {WIND_SPEED,12,3},{GPS_SPEED,5.5f,.5f},{WATER_SPEED,5.2f,.4f},
            {DEPTH,12,2},{BAROMETRIC_PRESSURE,1.0132f,.001f}})
            history_put(item,base+amplitude*std::sin(second/17.0));
    }
    const float values[]={12.3f,40,8.1f,65,5.5f,123.4f,37.8f,-122.4f,
        1.0132f,22,65,1,12.7f,5.2f,18,12,121.3f,4.5f,-7.2f,2.5f,-8.5f,45296,0,0,0,-3.2f,113.4f};
    static_assert(sizeof(values)/sizeof(*values)==DISPLAY_COUNT);
    for (int i=0;i<DISPLAY_COUNT;++i) display_data_update(display_item_e(i),values[i],USB_NMEA_DATA);
    route_info.xte=.2f; route_info.brg=160;route_info.target_bearing=158;
    route_info.wpt_lat=37.82f;route_info.wpt_lon=-122.36f;
    ship target;target.mmsi=990000001;target.name="TEST";target.sog=0;target.cog=NAN;
    target.lat=37.8f+.1f/60;target.lon=-122.4f+.2f/(60*std::cos(deg2rad(37.8f)));
    target.timestamp=10000000;ships[target.mmsi]=target;
}
static std::vector<uint8_t> frame(size_t index) {
    for (int i=0;i<6;++i) display_render_page_for_test(index);
    return {framebuffer,framebuffer+hardware.width*hardware.height/(hardware_is_rgb()?1:4)};
}

static bool command_font_check()
{
    auto make_command=[] {
        auto command=display_make_widget("pypilot",PYPILOT,"",-1,false,"pypilot_command");
        command->w=hardware.width/2;
        command->h=(hardware.height-(hardware.width+60)/18)/2;
        command->fit();
        return command;
    };
    auto render=[](display &command) {
        draw_clear(true);draw_color(TEXT_COLOR);command.render();
        return std::vector<uint8_t>(framebuffer,framebuffer+hardware.width*hardware.height/(hardware_is_rgb()?1:4));
    };
    auto fresh=make_command(), switched=make_command();
    autopilot_enabled=false;
    auto initial=render(*fresh);
    linux_write_screenshot("standby-initial.ppm");
    autopilot_enabled=true;
    auto initial_angle=render(*switched);
    autopilot_enabled=false;
    auto after_angle=render(*switched);
    linux_write_screenshot("standby-after-angle.ppm");
    if (initial!=after_angle) {
        std::cerr<<"FAIL: initial standby differs from standby after an angle\n";
        return false;
    }
    assert(render(*fresh)==initial);
    for (bool enabled : {true,false,true,false}) {
        autopilot_enabled=enabled;
        const auto &expected=enabled?initial_angle:initial;
        if (render(*fresh)!=expected || render(*switched)!=expected) {
            std::cerr<<"FAIL: command font does not resize after switching to "<<(enabled?"angle":"standby")<<"\n";
            return false;
        }
    }
    std::cout<<"PASS "<<(hardware_is_rgb()?"rgb":"mono")<<": standby/angle transitions resize both ways and unchanged text stays stable\n";
    return true;
}
static void text_color_check()
{
    auto render=[](display &widget, color_e previous) {
        draw_clear(true); draw_color(previous); widget.render();
        return std::vector<uint8_t>(framebuffer,framebuffer+hardware.width*hardware.height/(hardware_is_rgb()?1:4));
    };
    for (bool pilot : {false,true}) {
        auto make=[&](color_e color) {
            auto view=display_make_widget(pilot?"pypilot":"numeric",pilot?PYPILOT:GPS_SPEED,"",-1,false,
                                          pilot?"pypilot_mode":"gps_speed",color);
            view->w=page_width; view->h=page_height;view->fit();return view;
        };
        auto white=make(TEXT_COLOR), red=make(GAUGE_DIAL_COLOR), green=make(GAUGE_RING_COLOR);
        auto expected=render(*white,TEXT_COLOR);
        assert(render(*white,GAUGE_DIAL_COLOR)==expected && render(*white,TRUE_WIND_ARROW_COLOR)==expected);
        auto red_frame=render(*red,GAUGE_RING_COLOR),green_frame=render(*green,GAUGE_DIAL_COLOR);
        if (hardware_is_rgb()) assert(red_frame!=green_frame && red_frame!=expected);
        else assert(red_frame==green_frame && red_frame==expected);
        assert(render(*white,GAUGE_RING_COLOR)==expected);
    }
    web_dashboard_setup();web_dashboard_open(999);
    auto response=web_dashboard_receive(999,R"({"op":"subscribe","values":["pypilot_mode","gps_speed"],"histories":[]})");
    assert(response.find("subscribed")!=std::string::npos);
    bool received=false;
    for (const auto &message : web_dashboard_poll()) if(message.client==999) {
        rapidjson::Document data;data.Parse(message.body.c_str());
        assert(data["values"]["pypilot_mode"]["text"]=="compass");
        assert(!data["values"]["pypilot_mode"].HasMember("value"));
        assert(data["values"]["gps_speed"]["value"].IsNumber());
        received=true;
    }
    assert(received);web_dashboard_close(999);
    std::cout<<"PASS text widgets: explicit/default colors independent of previous widget; mono preserved; textual pypilot omits null value\n";
}

static bool geometry_equal(const rapidjson::Value &a,const rapidjson::Value &b) {
    if (a.IsNull() || b.IsNull()) return a.IsNull() && b.IsNull();
    for (const char *key:{"rect","expanding","rows","cols"}) {
        if (a.HasMember(key)!=b.HasMember(key)) return false;
        if (a.HasMember(key) && a[key]!=b[key]) return false;
    }
    if (a.HasMember("cells")!=b.HasMember("cells")) return false;
    if (a.HasMember("cells")) {
        if (a["cells"].Size()!=b["cells"].Size()) return false;
        for (unsigned i=0;i<a["cells"].Size();++i)
            if (!geometry_equal(a["cells"][i],b["cells"][i])) return false;
    }
    return true;
}

static void compact_label_check() {
    for(int height:{10,14,16,24}) {
        auto ink=[&](const std::string &label) {
            auto view=display_make_widget("numeric",AIR_TEMPERATURE,label);
            view->w=page_width;view->h=height;view->fit();
            draw_clear(true);view->render();
            unsigned count=0;
            // The value is centred farther right; only the label can put ink
            // in the first 16 logical columns of this wide temperature strip.
            for(int y=0;y<height;++y)for(int x=0;x<16;++x) {
                int px=x,py=y;
                if(settings.rotation==1){px=hardware.width-1-y;py=x;}
                else if(settings.rotation==2){px=hardware.width-1-x;py=hardware.height-1-y;}
                else if(settings.rotation==3){px=y;py=hardware.height-1-x;}
                const int i=py*hardware.width+px;
                count+=hardware_is_rgb()?framebuffer[i]!=0:((framebuffer[i/4]>>(2*(i%4)))&3)!=0;
            }
            return count;
        };
        assert(ink(" ")==0);
        assert(ink("Air Temp")>0 && "A short row must keep a label that fits beside the value");
    }
    std::cout<<"PASS compact labels: 10-24px temperature rows retain their label beside the value\n";
}

static void label_placement_check() {
    // The 86x16 battery cell cannot fit both full strings even at size 8.
    // At 86x20 they fit exactly stacked; a wider row fits them side by side.
    struct example { int width,height,value_font,label_font;bool above; };
    const auto pixels=[] {
        return std::vector<uint8_t>(framebuffer,framebuffer+hardware.width*hardware.height/(hardware_is_rgb()?1:4));
    };
    for(const auto &e:std::vector<example>{{86,16,14,0,false},{86,20,9,8,true},{267,40,36,12,false}}) {
        if(e.width>page_width)continue;
        auto view=display_make_widget("numeric",BATTERY_VOLTAGE);
        view->w=e.width;view->h=e.height;view->fit();
        const std::string value="12.70V",label="Battery Voltage";
        draw_clear(true);draw_color(TEXT_COLOR);
        int font=e.label_font,label_w=0,label_h=0;
        if(font) {assert(draw_set_font(font));label_w=draw_text_width(label);label_h=std::max(font,draw_text_height(label));}
        font=e.value_font;assert(draw_set_font(font));
        const int value_w=draw_text_width(value)+2,value_h=std::max(font+1,draw_text_height(value));
        const int offset=e.label_font && !e.above?label_w+1:0;
        const int vx=offset+(e.width-offset-value_w)/2;
        const int vy=e.above?label_h+(e.height-label_h-value_h)/2:(e.height-value_h)/2;
        draw_text(vx,vy,value);
        if(e.label_font) {
            font=e.label_font;draw_set_font(font);
            draw_text(e.above?(e.width-label_w)/2:1,e.above?0:(e.height-label_h)/2,label);
        }
        const auto expected=pixels();
        for(int repeat=0;repeat<3;++repeat) {
            draw_clear(true);view->render();
            assert(pixels()==expected && "Label/value layout overlaps or changes on a repeated draw");
        }
    }
    std::cout<<"PASS battery labels: above, beside, or hidden when neither fits; cached rendering stays identical\n";
}

static void widget_images(size_t page_index, const rapidjson::Value &node,
                          std::vector<size_t> path = {})
{
    if (node.IsNull()) return;
    if (node.HasMember("cells")) {
        for (unsigned i=0; i<node["cells"].Size(); ++i) {
            auto child=path;child.push_back(i);
            widget_images(page_index,node["cells"][i],std::move(child));
        }
        return;
    }
    display *d=display_render_widget_for_test(page_index,path);
    if (d->w<=0 || d->h<=0) return;
    std::string filename=std::string("widget-")+char('A'+page_index);
    for (auto cell:path) filename+='-'+std::to_string(cell);
    std::ofstream file(filename+".ppm",std::ios::binary);
    file<<"P6\n"<<d->w<<' '<<d->h<<"\n255\n";
    for (int y=d->y; y<d->y+d->h; ++y) for (int x=d->x; x<d->x+d->w; ++x) {
        int px=x,py=y;
        if (settings.rotation==1) {px=hardware.width-1-y;py=x;}
        else if (settings.rotation==2) {px=hardware.width-1-x;py=hardware.height-1-y;}
        else if (settings.rotation==3) {px=y;py=hardware.height-1-x;}
        unsigned char rgb[3]={0,0,0};
        if (px>=0 && py>=0 && px<hardware.width && py<hardware.height) {
            int i=py*hardware.width+px;
            if (hardware_is_rgb()) {
                unsigned v=framebuffer[i],r=v>>5,g=(v>>2)&7,b=v&3;
                rgb[0]=(r<<5)|(r<<2)|(r>>1);rgb[1]=(g<<5)|(g<<2)|(g>>1);rgb[2]=b*85;
            } else {
                unsigned v=(framebuffer[i/4]>>(2*(i%4)))&3;
                rgb[0]=rgb[1]=rgb[2]=(settings.invert?3-v:v)*85;
            }
        }
        file.write(reinterpret_cast<char *>(rgb),3);
    }
    assert(file.good());
    d->x=node["rect"][0].GetInt();d->y=node["rect"][1].GetInt();
    d->fit();
}

int main(int argc,char **argv) {
    if (argc!=5) { std::cerr<<"Usage: testdisplaypages rgb|mono|none DATA_DIR ROTATION STATUS\n";return 2; }
    const bool render=std::string(argv[1])!="none";
    host_options.rgb=std::string(argv[1])!="mono";host_options.data_dir=std::filesystem::absolute(argv[2]);
    host_options.render_display=render;
    host_options.rotation=std::stoi(argv[3]);host_options.frames=render?2:0;host_options.headless=true;
    host_options.square_layout=std::getenv("MFD_CHECK_SQUARE_LAYOUT")!=nullptr;
    if (!render) host_options.run_for=.2;
    host_options.network=host_options.mdns=host_options.web=host_options.sound=false;
    linux_initialize(argc,argv);
    history_storage_config config;config.capacity=0;
    history_backend backend{nullptr,read_history,write_history,clock_history,retained_history};
    assert(history_configure(config,&backend));app_main();
    if (!render) {
        assert(!framebuffer);
        assert(display_get_pages().size()>=25);
        display_data_update(WIND_SPEED,12,USB_NMEA_DATA);
        display_data_update(BATTERY_VOLTAGE,12.7f,USB_NMEA_DATA);
        float value;
        assert(display_data_get(WIND_SPEED,value) && value==12);
        fixed_time=true; // wind expires after five seconds; voltage after thirty.
        display_poll();linux_present();
        assert(!display_data_get(WIND_SPEED,value));
        assert(display_data_get(BATTERY_VOLTAGE,value) && value==12.7f);
        assert(!framebuffer);
        std::cout<<"PASS no LCD: no framebuffer, page catalog and data expiry still work\n";
        linux_shutdown();return 0;
    }
    if (std::getenv("MFD_CHECK_PAGE_NAVIGATION")) {
        settings_select_pages("A,C");display_poll();
        settings.cur_page=0;display_change_page(1);assert(settings.cur_page==2);
        display_change_page(-1);assert(settings.cur_page==0);
        display_change_page(-1);assert(settings.cur_page==2);
        settings_select_pages("");display_poll();assert(settings.cur_page==-1);
        display_change_page(1);assert(settings.cur_page==-1);
        display_auto();assert(settings.enabled_dashboard_pages.empty());
        display_data_update(WIND_SPEED,12,USB_NMEA_DATA);
        display_data_update(WIND_ANGLE,40,USB_NMEA_DATA);
        display_auto();display_poll();
        assert(settings.enabled_dashboard_pages=="A,B,C" && settings.cur_page==0);
        for (const auto &info:display_get_pages()) if(info.dashboard_id.empty()) assert(!info.enabled);
        std::cout<<"PASS "<<argv[1]<<": dashboard-only next/previous, all-disabled state and data-based auto-enable\n";
        linux_shutdown();return 0;
    }
    fixture();
    compact_label_check();
    label_placement_check();
    if (std::getenv("MFD_CHECK_TEXT_COLORS")) {
        text_color_check();linux_shutdown();return 0;
    }
    if (std::getenv("MFD_CHECK_COMMAND_FONT")) {
        bool ok=command_font_check();linux_shutdown();return ok?0:1;
    }
    rapidjson::Document geometry;auto json=display_dashboard_geometry();geometry.Parse(json.c_str());
    assert(!geometry.HasParseError() && geometry["builtins"].Size()==25 && geometry["pages"].Size()==26);
    std::ofstream("geometry.json")<<json;
    if (std::getenv("MFD_JSON_FRAMES")) {
        // Compare a saved JSON layout across format migrations, independently
        // of intentional edits that no longer match the old C++ references.
        std::ofstream hashes("frames.json");hashes<<"{";
        for (unsigned i=0;i<geometry["pages"].Size();++i) {
            auto pixels=frame(25+i);
            uint64_t hash=14695981039346656037ULL;
            for (uint8_t pixel:pixels) { hash^=pixel;hash*=1099511628211ULL; }
            if(i)hashes<<",";
            hashes<<"\""<<geometry["pages"][i]["id"].GetString()<<"\":\""<<hash<<"\"";
        }
        hashes<<"}\n";
        linux_shutdown();return 0;
    }
    const bool save_images=std::getenv("MFD_KEEP_IMAGES");
    std::set<std::vector<uint8_t>> distinct;
    for (int i=0;i<25;++i) {
        const char letter='A'+i;
        if (!geometry_equal(geometry["builtins"][i],geometry["pages"][i]["grid"])) {
            std::cerr<<"Geometry differs: "<<letter<<"\n";return 1;
        }
        auto original=frame(i);
        if (save_images) linux_write_screenshot(std::string("native-")+letter+".ppm");
        auto dashboard=frame(25+i);
        if (save_images || original!=dashboard) linux_write_screenshot(std::string("dashboard-")+letter+".ppm");
        if (original!=dashboard) {std::cerr<<"Pixels differ: "<<letter<<"\n";return 1;}
        distinct.insert(original);
        if (std::getenv("MFD_KEEP_WIDGET_IMAGES")) widget_images(i,geometry["builtins"][i]);
        std::cout<<"PASS "<<argv[1]<<" rotation "<<argv[3]<<" status "<<argv[4]<<" page "<<letter<<" geometry and pixels\n";
    }
    assert(distinct.size()>=24); // J and R can coincide for some input/scale choices.
    assert(geometry["pages"][25]["id"]=="display_z");
    assert(geometry["pages"][25]["name"]=="Sailing");
    frame(50); // Z has no C++ reference page, but must render in every orientation.
    if (save_images) linux_write_screenshot("dashboard-Z.ppm");
    linux_shutdown();
}
