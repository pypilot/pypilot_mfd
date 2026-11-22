/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include "platform.h"
#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <rapidjson/document.h>
#include "keys.h"
// Exercise the real private menu classes, linking the other application objects.
#include "../main/menu.cpp"

extern "C" void app_main();
static int hook_calls;
static void free_hook() { ++hook_calls; }
static int64_t test_time;
extern "C" int64_t __real_esp_timer_get_time();
extern "C" int64_t __wrap_esp_timer_get_time() { return test_time ? test_time : __real_esp_timer_get_time(); }
extern uint8_t *framebuffer;

static std::vector<uint8_t> frame() {
    return {framebuffer, framebuffer + hardware.width*hardware.height/(hardware_is_rgb()?1:4)};
}

static void display_controls_check() {
    menu *display=nullptr;
    for(auto *item:main_menu->menu_items->items)
        if(auto *entry=dynamic_cast<menu_item_menu *>(item);entry && entry->label=="Display")
            display=dynamic_cast<menu *>(entry->item_menu);
    assert(display);
    const auto has=[&](const char *name) {
        for(auto *item:display->menu_items->items)
            if(auto *label=dynamic_cast<menu_label *>(item);label && label->label==name)return true;
        return false;
    };
    assert(has("Backlight"));
    assert(has("Contrast")==!hardware_is_rgb() && has("Invert")==!hardware_is_rgb());
    assert(has("Color Scheme")==hardware_is_rgb());
    std::cout<<"PASS display controls: RGB palette selection; monochrome contrast and inversion\n";
    const auto check_layout=[](menu_choice &view) {
        const auto &grid=*view.menu_items;
        const int total=view.choices.size()+1, count=std::min(total,landscape?5:7);
        assert(int(grid.items.size())==count && grid.rows==count);
        assert(view.offset>=0 && view.offset<=total-count);
        assert(view.selected==view.offset+view.position && view.position<count);
        int index=view.offset;
        for(auto *item:grid.items) {
            const auto *label=dynamic_cast<menu_label *>(item);
            assert(label && label->label==(index==int(view.choices.size())?"Back":view.choices[index]));
            assert(item->w>0 && item->h>0);
            assert(item->x>=grid.x && item->y>=grid.y);
            assert(item->x+item->w<=grid.x+grid.w && item->y+item->h<=grid.y+grid.h);
            draw_clear(true);const auto blank=frame();
            draw_color(TEXT_COLOR);item->render();
            assert(frame()!=blank && "Every visible menu item must draw text");
            ++index;
        }
    };
    SettingsChoice choices({"dark","day","night","sky","mars","harbor","ocean",
                            "sunset","dawn","red","green","blue"},"night");
    menu choice_parent("Choice parent");
    menu_choice dynamic("Color Scheme",choices);
    choice_parent.add_menu(&dynamic);
    dynamic.render();check_layout(dynamic);
    assert(dynamic.selected==choices.choice && dynamic.offset==0);
    const auto *first_item=dynamic.menu_items->items.front();
    dynamic.arrows(-1);dynamic.render();check_layout(dynamic);
    assert(dynamic.selected==3 && dynamic.offset==0 && dynamic.menu_items->items.front()==first_item);

    const int limit=landscape?5:7;
    for(int selected=4;selected<=int(choices.choices.size());++selected) {
        dynamic.arrows(-1);dynamic.render();check_layout(dynamic);
        assert(dynamic.selected==selected && dynamic.offset==std::max(0,selected-limit+1));
        if(selected==limit+1) {
            dynamic.select(); // Select the full-list item, not its visible row number.
            assert(choices.choice==selected);
        }
    }
    assert(dynamic_cast<menu_label *>(dynamic.menu_items->items.back())->label=="Back");
    dynamic.arrows(-1);dynamic.render();check_layout(dynamic);
    assert(dynamic.selected==0 && dynamic.offset==0);
    dynamic.arrows(1);dynamic.render();check_layout(dynamic);
    assert(dynamic.selected==int(choices.choices.size()));

    // Orientation changes keep the highlighted item visible with the new cap.
    const bool original_landscape=landscape;
    landscape=!landscape;dynamic.render();check_layout(dynamic);
    assert(dynamic.selected==int(choices.choices.size()));
    landscape=original_landscape;dynamic.render();check_layout(dynamic);

    curmenu=&dynamic;dynamic.select();
    assert(curmenu==&choice_parent); // Back must retain its actual parent.
    dynamic.render();check_layout(dynamic);
    assert(dynamic.selected==choices.choice); // Re-entry reveals the chosen value.
    while(dynamic.selected>0) {
        const int offset=dynamic.offset,selected=dynamic.selected-1;
        dynamic.arrows(1);dynamic.render();check_layout(dynamic);
        assert(dynamic.selected==selected && dynamic.offset==std::min(offset,selected));
    }
    choices.choices.push_back("new");choices.set("new");
    dynamic.render();check_layout(dynamic);
    assert(dynamic.selected==choices.choice);
    choices.choices={"dark","day"};choices.set("dark");
    dynamic.render();check_layout(dynamic);
    assert(dynamic.offset==0 && dynamic.position==0 && dynamic.menu_items->items.size()==3);
    assert(dynamic_cast<menu_label *>(dynamic.menu_items->items.back())->label=="Back");
    menu_reset();
    std::cout<<"PASS choice scrolling: 7 portrait/5 landscape including Back, edge scrolling, wrap, selection, orientation changes and live list updates\n";
}

static void power_persistence_check() {
    const auto saved_page=[] {
        std::ifstream file("settings.json");
        const std::string json((std::istreambuf_iterator<char>(file)),{});
        rapidjson::Document data;data.Parse(json.c_str());
        assert(!data.HasParseError() && data.HasMember("cur_page"));
        return data["cur_page"].GetInt();
    };
    const auto tap=[](int button) {
        linux_set_button(button,true);keys_poll();
        test_time+=50*1024;
        linux_set_button(button,false);keys_poll();
    };
    menu_reset();settings_select_pages("*");display_refresh_dashboard_pages();
    settings.cur_page=0;settings.power_button=ChoicePowerButton("screenoff");
    display_toggle(true);settings_store();
    tap(0); // Same path as GLUT Up/4; normal navigation stays in RAM.
    assert(settings.cur_page==1 && saved_page()==0);
    tap(3); // A short screen-only toggle should not write flash.
    assert(saved_page()==0);
    display_toggle(true);
    linux_set_button(3,true);keys_poll(); // Space/1 is the PWR input.
    test_time+=600*1024;keys_poll();
    assert(saved_page()==1 && "Holding power must save the selected page before restart");
    linux_set_button(3,false);keys_poll();

    for(const char *mode:{"powerdown","powersave"}) {
        display_toggle(true);settings.power_button=ChoicePowerButton(mode);
        settings.cur_page=0;settings_store();
        tap(0);tap(0);assert(settings.cur_page==2 && saved_page()==0);
        tap(3);assert(saved_page()==2 && "Power-button sleep must save settings");
    }
    settings.cur_page=0;
    settings_load();display_setup();display_change_page(0);
    assert(settings.cur_page==2 && display_get_pages()[2].letter=="C");
    std::cout<<"PASS power key: held restart and sleep save the page; navigation/screenoff avoid writes; startup restores it\n";
}

static void course_plot_check() {
    course_alarm_display plot;
    plot.x = page_width/4; plot.y = page_height/4;
    plot.w = page_width/2; plot.h = page_height/2;
    for (int target : {0, 45, 90, 127, 180, 270, 359})
        for (int error : {5, 30, 60, 90}) {
            settings.course_alarm_course = target;
            settings.course_alarm_error = error;
            display_data_update(GPS_HEADING, target + 135, USB_NMEA_DATA);
            draw_clear(true);
            auto empty = frame();
            draw_color(TEXT_COLOR); plot.render();
            assert(frame() != empty);
            for (int y=0; y<(landscape?hardware.height:hardware.width); ++y)
                for (int x=0; x<(landscape?hardware.width:hardware.height); ++x) {
                    if (x>=plot.x && x<plot.x+plot.w && y>=plot.y && y<plot.y+plot.h) continue;
                    int px=x, py=y;
                    if (settings.rotation==1) {px=hardware.width-1-y;py=x;}
                    else if (settings.rotation==2) {px=hardware.width-1-x;py=hardware.height-1-y;}
                    else if (settings.rotation==3) {px=y;py=hardware.height-1-x;}
                    const int index=py*hardware.width+px;
                    if (hardware_is_rgb()) assert(framebuffer[index]==empty[index]);
                    else {
                        const int mask=3<<(2*(index%4));
                        assert((framebuffer[index/4]&mask)==(empty[index/4]&mask));
                    }
                }
        }
    extern void data_timeout();
    test_time += 6000000; data_timeout();
    settings.course_alarm_error=30;
    settings.course_alarm_course=0;draw_clear(true);draw_color(TEXT_COLOR);plot.render();auto zero=frame();
    settings.course_alarm_course=90;draw_clear(true);draw_color(TEXT_COLOR);plot.render();assert(frame()==zero);
    settings.course_alarm_error=60;draw_clear(true);draw_color(TEXT_COLOR);plot.render();assert(frame()!=zero);
}

static void alarm_controls_check() {
    weather_alarm_menu weather;
    depth_alarm_menu depth;
    assert(weather.menu_items->items.size()==3 && depth.menu_items->items.size()==2);
    auto &pressure=*static_cast<menu_item_int *>(weather.menu_items->items.front());
    settings.weather_alarm_min_pressure=0;
    pressure.select(); pressure.setting.arrows(1);
    assert(settings.weather_alarm_min_pressure==900 && pressure.setting.str()=="900");
    pressure.setting.arrows(-1);
    assert(settings.weather_alarm_min_pressure==0 && pressure.setting.str()=="off");
    settings.anchor_alarm_distance=0;
    settings.course_alarm_error=5; settings.course_alarm_course=0;
    display_data_update(GPS_HEADING,45,USB_NMEA_DATA);
    in_menu=true; pressure.select();
    test_time+=6000000; alarm_poll();
    assert(curmenu==&pressure.setting && settings.weather_alarm_min_pressure==0);
    std::string reason; ++test_time; alarm_last(COURSE_ALARM,reason);assert(reason=="course");
    curmenu=&weather; weather.position=2;
    test_time+=6000000; alarm_poll();assert(curmenu==&weather && weather.position==2);
    in_menu=false;test_time+=6000000;alarm_poll();
    assert(in_menu && curmenu==alarm_menus[COURSE_ALARM]);
    menu_reset(); menu_switch_alarm(AIS_ALARM);assert(!curmenu); // No AIS menu is registered.
    settings.course_alarm_error=0;

    // A first pressure sample must not produce a rate; a 2 mbar/sec drop
    // exceeds 1 mbar/min even with the existing 0.1 smoothing factor.
    settings.weather_alarm_pressure_rate_value=1;
    display_data_update(BAROMETRIC_PRESSURE,1.015f,USB_NMEA_DATA);alarm_poll();
    assert(alarm_last(WEATHER_ALARM,reason)==0);
    test_time+=1000000;
    display_data_update(BAROMETRIC_PRESSURE,1.013f,USB_NMEA_DATA);alarm_poll();
    ++test_time;assert(alarm_last(WEATHER_ALARM,reason)==0 && reason=="pressure rate");
    settings.weather_alarm_pressure_rate_value=0;alarm_poll();
    settings.depth_alarm_min=5;
    test_time+=6000000;display_data_update(DEPTH,3,USB_NMEA_DATA);alarm_poll();
    ++test_time;alarm_last(DEPTH_ALARM,reason);assert(reason=="min depth");
    settings.depth_alarm_min=0;alarm_poll();

    // Refitting must keep the current editor and live data, and be reversible.
    in_menu=true;pressure.select();
    display_data_update(GPS_HEADING,123,USB_NMEA_DATA);
    settings.cur_page=2;
    rapidjson::Document before,after;
    before.Parse(display_dashboard_geometry().c_str());
    const bool status=settings.show_status;
    settings.show_status=!status;display_poll();
    assert(curmenu==&pressure.setting && pressure.setting.h==page_height);
    float heading;
    assert(settings.cur_page==2 && display_data_get(GPS_HEADING, heading) && heading==123);
    after.Parse(display_dashboard_geometry().c_str());
    assert(after["height"]!=before["height"]);
    settings.show_status=status;test_time+=200001;display_poll();
    after.Parse(display_dashboard_geometry().c_str());
    assert(before["pages"]==after["pages"] && before["height"]==after["height"]);
    assert(curmenu==&pressure.setting && pressure.setting.h==page_height);
    menu_reset();
    if (const char *directory=std::getenv("MFD_MENU_IMAGES")) {
        std::filesystem::create_directories(directory);
        settings.course_alarm_error=30;settings.course_alarm_course=60;
        display_data_update(GPS_HEADING,80,USB_NMEA_DATA);
        for (menu_page *m : {static_cast<menu_page *>(alarm_menus[COURSE_ALARM]),
                            static_cast<menu_page *>(&weather), static_cast<menu_page *>(&depth)}) {
            draw_clear(true);draw_color(TEXT_COLOR);m->render();
            linux_write_screenshot(std::string(directory)+"/"+m->description+".ppm");
        }
    }
}

int main(int argc, char **argv)
{
    char directory[]="/tmp/pypilot-menu-test.XXXXXX";
    assert(mkdtemp(directory));
    host_options.data_dir=directory;
    host_options.rgb=argc<2 || std::string(argv[1])!="mono";
    host_options.rotation=argc<3 ? 0 : std::atoi(argv[2]);
    host_options.headless=true;
    host_options.render_display=true;
    host_options.frames=2;
    host_options.network=host_options.mdns=host_options.web=host_options.sound=false;
    linux_initialize(argc,argv);
    app_main();
    display_controls_check();
    test_time=10000000;

    menu parent("Hook test");
    settings.anchor_alarm_distance=10;
    settings.anchor_lat=1;settings.anchor_lon=2;
    settings.course_alarm_error=5;settings.course_alarm_course=90;
    alarm_poll();
    assert(std::isnan(alarm_anchor_dist) && std::isnan(alarm_course_error) && settings.course_alarm_course==90);
    menu_item_anchor_alarm anchor(&parent);
    menu_item_course_alarm course(&parent);
    assert(settings.anchor_lat==1 && settings.anchor_lon==2 && settings.course_alarm_course==90);
    course.select();course.setting.arrows(1);menu_select();
    assert(settings.course_alarm_error==0 && settings.course_alarm_course==90);
    display_data_update(LATITUDE,11,USB_NMEA_DATA);
    display_data_update(LONGITUDE,22,USB_NMEA_DATA);
    display_data_update(GPS_HEADING,110,USB_NMEA_DATA);

    // An external change after construction must be picked up on entering.
    settings.anchor_alarm_distance=30;
    anchor.select();assert(curmenu==&anchor.setting && anchor.setting.setting==30);
    anchor.setting.arrows(1);
    assert(anchor.setting.setting==40 && settings.anchor_alarm_distance==30);
    display_data_update(LATITUDE,38.1f,USB_NMEA_DATA);
    display_data_update(LONGITUDE,-123.2f,USB_NMEA_DATA);
    assert(settings.anchor_lat==1 && settings.anchor_lon==2);
    menu_select();
    assert(curmenu==&parent && settings.anchor_alarm_distance==40);
    assert(settings.anchor_lat==38.1f && settings.anchor_lon==-123.2f);

    settings.course_alarm_error=10;
    course.select();assert(curmenu==&course.setting && course.setting.setting==10);
    const int edited_error=10+course.setting.step;
    course.setting.arrows(1);
    assert(course.setting.setting==edited_error && settings.course_alarm_error==10);
    display_data_update(GPS_HEADING,127.9f,USB_NMEA_DATA);
    assert(settings.course_alarm_course==90);
    menu_select();
    assert(curmenu==&parent && settings.course_alarm_error==edited_error && settings.course_alarm_course==127);
    for (int i=0;i<3;++i) {
        alarm_poll();
        assert(settings.course_alarm_course==127 && std::fabs(alarm_course_error-.9f)<.001f);
    }
    settings.course_alarm_course=359;
    display_data_update(GPS_HEADING,1,USB_NMEA_DATA);alarm_poll();
    assert(alarm_course_error==2 && settings.course_alarm_course==359);
    settings.course_alarm_course=1;
    display_data_update(GPS_HEADING,359,USB_NMEA_DATA);alarm_poll();
    assert(alarm_course_error==2 && settings.course_alarm_course==1);
    settings.course_alarm_course=127;
    display_data_update(GPS_HEADING,127.9f,USB_NMEA_DATA);
    settings_store();settings.course_alarm_course=0;settings_load();
    assert(settings.course_alarm_course==127 && settings.course_alarm_error==edited_error);

    // Abandoning an editor leaves the live setting alone; reopening refreshes it.
    anchor.select();anchor.setting.arrows(1);menu_reset();
    assert(settings.anchor_alarm_distance==40);
    settings.anchor_alarm_distance=60;anchor.select();assert(anchor.setting.setting==60);
    menu_reset();
    course.select();course.setting.arrows(1);menu_reset();
    assert(settings.course_alarm_error==edited_error);
    settings.course_alarm_error=25;course.select();assert(course.setting.setting==25);
    menu_reset();

    int value=5;
    menu_item_int plain(&parent,"Plain",value,0,10,1);
    plain.select();plain.setting.arrows(1);assert(value==6);
    menu_select();assert(curmenu==&parent); // Empty hooks must be safe.
    menu_item_int hooked(&parent,"Hooked",value,0,10,1,false,free_hook);
    hooked.select();hooked.setting.arrows(1);assert(hook_calls==0);
    menu_select();assert(curmenu==&parent && hook_calls==1);

    // Full menu labels must not select one of the numeric-only large fonts.
    for (const std::string label : {"Current:", "Last alarm:", "Decreasing Depth"}) {
        int width=page_width, height=40;
        assert(selectFont(width,height,label));
        for (char c:label) if(c!=' ') assert(draw_text_width(std::string(1,c))>0);
    }

    course_plot_check();
    alarm_controls_check();
    power_persistence_check();

    linux_shutdown();
    std::filesystem::current_path("/");
    std::filesystem::remove_all(directory);
    std::cout<<"PASS menu: hooks, deferred updates, north wrap, bounded course rays, single-entry alarms, editing protection, pressure units and live status reflow\n";
}
