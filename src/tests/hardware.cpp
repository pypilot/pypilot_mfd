/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include <cassert>
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <unistd.h>
#include <vector>
#include <cmath>
#include "draw.h"
#include "extio.h"
#include "settings.h"

extern uint8_t *framebuffer;

static unsigned pixel(int x, int y)
{
    const int i = y * hardware.width + x;
    return hardware_is_rgb() ? framebuffer[i] : (framebuffer[i/4] >> (2*(i%4))) & 3;
}

static std::vector<unsigned> image()
{
    std::vector<unsigned> result(hardware.width*hardware.height);
    for (int y=0;y<hardware.height;++y)
        for (int x=0;x<hardware.width;++x) result[y*hardware.width+x]=pixel(x,y);
    return result;
}

static unsigned reference_mix(unsigned source,unsigned background,unsigned coverage) {
    const unsigned r=(((source>>5)*coverage+(background>>5)*(7-coverage)+3)/7)<<5;
    const unsigned g=((((source>>2)&7)*coverage+((background>>2)&7)*(7-coverage)+3)/7)<<2;
    const unsigned b=((source&3)*coverage+(background&3)*(7-coverage)+3)/7;
    return r|g|b;
}
static uint8_t scheme_color(size_t scheme,color_e role) {
    uint8_t colors[COLOR_COUNT];color_resolve_rgb332(color_scheme_rgb222[scheme],colors);return colors[role];
}
static void check_color_schemes()
{
    if(!hardware_is_rgb())return;
    const unsigned expanded[]={0,2,5,7};
    for(unsigned code=0;code<64;++code) {
        const unsigned r=code>>4,g=(code>>2)&3,b=code&3;
        assert(color_rgb222_to_rgb332(code)==((expanded[r]<<5)|(expanded[g]<<2)|b));
        assert(color_rgb222_to_rgb888(code)==((r*85<<16)|(g*85<<8)|(b*85)));
    }
    for(unsigned a=0;a<8;++a)for(unsigned source=0;source<256;++source)for(unsigned dest=0;dest<256;++dest)
        assert(color_blend332(source,dest,a)==reference_mix(source,dest,a));
    const auto scene=[] {
        draw_clear(true);
        draw_color(TEXT_COLOR);draw_line(10,12,170,97);draw_circle(90,110,26,28);
        draw_color(GAUGE_RING_COLOR);draw_circle(110,120,45,4);
        draw_color(GAUGE_DIAL_COLOR);draw_triangle_fp(35.25f,20.5f,140.75f,42.25f,70.5f,155.75f);
        draw_color(APPARENT_WIND_ARROW_COLOR);draw_line_fp(8.5f,155.25f,180.75f,60.5f);
        draw_color(TEXT_COLOR);int font=30;draw_set_font(font);
        draw_text(20,180,"Mi 12.7V");draw_text_fp(20.25f,220.5f,"Text");
        draw_color(HEADING_BOX_COLOR);draw_box(200,20,50,40);
        draw_color(HEADING_TEXT_COLOR);draw_text(203,23,"12");
    };
    draw_setup(0);settings.color_scheme.set("dark");scene();const auto original=image();
    for(size_t scheme=0;scheme<COLOR_SCHEME_COUNT;++scheme) {
        settings.color_scheme.set(color_scheme_names[scheme]);draw_clear(true);
        assert(pixel(0,0)==scheme_color(scheme,DISPLAY_BACKGROUND_COLOR));
        for(int role=0;role<COLOR_COUNT;++role)for(int coverage=0;coverage<8;++coverage) {
            const auto bg=color_roles[role].background;
            draw_color(bg);draw_box(5,5,1,1);
            draw_color(color_e(role));draw_line_shaded(5,5,5,5,coverage);
            const unsigned source=scheme_color(scheme,color_e(role));
            const unsigned background=scheme_color(scheme,bg);
            assert(pixel(5,5)==reference_mix(source,background,coverage));
        }
        scene();const auto actual=image();scene();assert(image()==actual);
        if(scheme)assert(actual!=original);
    }
    settings.color_scheme.set("dark");scene();assert(image()==original);
    const int contrast=settings.contrast;
    settings.contrast=0;scene();assert(image()==original);
    settings.contrast=50;scene();assert(image()==original);settings.contrast=contrast;
    puts("PASS RGB role schemes: all foreground/background ramp endpoints and shades, source-over LUTs, switching, cached shapes and mono-only contrast");

    // Editing the selected scheme must rebuild its ramps even though its name
    // is unchanged. Exercise the real renderer and the actual atomic store.
    char previous[4096],directory[]="/tmp/mfd-live-colors.XXXXXX";
    assert(getcwd(previous,sizeof(previous)) && mkdtemp(directory) && !chdir(directory));
    color_schemes_load();
    std::string message="{\"action\":\"save\",\"id\":\"dark\",\"label\":\"Dark\",\"revision\":"+
        std::to_string(color_schemes_revision())+",\"colors\":{";
    for(size_t i=0;i<COLOR_BASE_COUNT;++i) {
        if(i)message+=',';
        message+='"'+std::string(color_roles[i].name)+"\":"+std::to_string(i==GAUGE_RING_COLOR?48:color_scheme_rgb222[0][i]);
    }
    message+="}}";std::string error;
    assert(color_schemes_update(message,error));
    draw_clear(true);draw_color(GAUGE_RING_COLOR);draw_box(0,0,1,1);assert(pixel(0,0)==0xe0);
    draw_color(AIS_TRACK_COLOR);draw_line_shaded(1,0,1,0,7);assert(pixel(1,0)==0x60);
    message="{\"action\":\"restore\",\"id\":\"dark\",\"revision\":"+std::to_string(color_schemes_revision())+'}';
    assert(color_schemes_update(message,error));
    draw_clear(true);draw_color(GAUGE_RING_COLOR);draw_box(0,0,1,1);assert(pixel(0,0)==0x1c);
    std::remove("color-schemes.json");assert(!chdir(previous));rmdir(directory);
    puts("PASS RGB222 conversions, live same-name edits, restoration and derived dim AIS tracks");
}

static void rotated_point(int &x,int &y,int rotation)
{
    int old=x;
    if(rotation==1) { x=hardware.width-y-1;y=old; }
    if(rotation==2) { x=hardware.width-x-1;y=hardware.height-y-1; }
    if(rotation==3) { x=y;y=hardware.height-old-1; }
}

static void check_rotated_text()
{
    draw_setup(0);draw_clear(true);draw_color(TEXT_COLOR);
    int font=12;assert(draw_set_font(font));
    assert(draw_text_width("12.5°C")==draw_text_width("12.5C"));
    draw_text(20,20,"Mi5");const auto reference=image();
    for(int rotation=0;rotation<4;++rotation) {
        const int height=rotation%2?hardware.width:hardware.height;
        for(auto [left,top]:std::vector<std::pair<int,int>>{{20,20},{-3,10},{20,height-8}}) {
            draw_setup(rotation);draw_clear(true);draw_color(TEXT_COLOR);
            draw_text(left,top,"Mi5");
            std::vector<unsigned> expected(reference.size());
            for(int y=0;y<hardware.height;++y) for(int x=0;x<hardware.width;++x) {
                unsigned value=reference[y*hardware.width+x];if(!value)continue;
                int px=x+left-20,py=y+top-20;rotated_point(px,py,rotation);
                if(px>=0&&px<hardware.width&&py>=0&&py<hardware.height) expected[py*hardware.width+px]=value;
            }
            assert(image()==expected && "Rotated/clipped glyph differs from its original pixels");
        }
    }
    draw_setup(0);
}

static void check_rotated_thick_lines()
{
    double reference_x=0,reference_y=0,reference_count=0;
    for(int rotation=0;rotation<4;++rotation) {
        draw_setup(rotation);draw_clear(true);draw_color(TEXT_COLOR);
        draw_thick_line(20,40,90,65,5);
        double xsum=0,ysum=0,count=0;
        for(int y=0;y<hardware.height;++y) for(int x=0;x<hardware.width;++x)
            if(pixel(x,y)) { xsum+=x;ysum+=y;++count; }
        assert(count>150);
        if(!rotation) {reference_x=xsum/count;reference_y=ysum/count;reference_count=count;}
        int x=std::lround(reference_x),y=std::lround(reference_y);rotated_point(x,y,rotation);
        assert(std::abs(xsum/count-x)<2 && std::abs(ysum/count-y)<2);
        assert(count>reference_count*.8 && count<reference_count*1.2);
    }
    draw_setup(0);
}

static void check_rotated_boxes()
{
    const unsigned white=hardware_is_rgb()?255:3;
    for(int rotation=0;rotation<4;++rotation) {
        draw_setup(rotation);draw_clear(true);draw_color(TEXT_COLOR);
        int width=rotation%2?hardware.height:hardware.width;
        int height=rotation%2?hardware.width:hardware.height;
        draw_box(0,0,width,height);
        for(unsigned value:image()) assert(value==white);
        draw_box(0,0,width,height,true);
        for(unsigned value:image()) assert(value==0);
        // Opaque black backing must erase existing graphics, including packed
        // edge pixels, rather than leave them visible through inverse text.
        draw_color(TEXT_COLOR);draw_box(0,0,width,height);
        draw_color(DISPLAY_BACKGROUND_COLOR);draw_box(1,2,7,5);
        for(int y=0;y<height;++y)for(int x=0;x<width;++x) {
            int px=x,py=y;rotated_point(px,py,rotation);
            assert(pixel(px,py)==(x>=1&&x<8&&y>=2&&y<7?0:white));
        }
        draw_box(0,0,width,height);
        for(unsigned value:image())assert(value==0);
        draw_color(TEXT_COLOR);
        draw_box(width-1,height-1,1,1);
        int x=width-1,y=height-1;rotated_point(x,y,rotation);
        assert(pixel(x,y)==white);
    }
    draw_setup(0);
}

static void check_shaded_lines()
{
    const unsigned green=hardware_is_rgb()?color_blend332(scheme_color(0,GAUGE_RING_COLOR),0,3):1;
    // Odd major-axis lengths avoid exact half-pixel ties, where a one-pixel
    // Bresenham line has two equally valid choices after rotation.
    for(auto end:std::vector<std::pair<int,int>>{{80,20},{20,80},{80,80},{81,43},{43,81},{1,81},{20,20}}) {
        draw_setup(0);draw_clear(true);draw_color(GAUGE_RING_COLOR);
        draw_line_shaded(20,20,end.first,end.second,3);
        const auto reference=image();
        size_t count=0;
        for(unsigned value:reference) {assert(value==0 || value==green);if(value)++count;}
        assert(count==size_t(std::max(std::abs(end.first-20),std::abs(end.second-20))+1));
        draw_clear(true);draw_line_shaded(end.first,end.second,20,20,3);
        assert(image()==reference);
        for(int rotation=1;rotation<4;++rotation) {
            draw_setup(rotation);draw_clear(true);
            draw_line_shaded(20,20,end.first,end.second,3);
            std::vector<unsigned> expected(reference.size());
            for(int y=0;y<hardware.height;++y)for(int x=0;x<hardware.width;++x) {
                int px=x,py=y;rotated_point(px,py,rotation);
                if(px>=0&&px<hardware.width&&py>=0&&py<hardware.height)
                    expected[py*hardware.width+px]=reference[y*hardware.width+x];
            }
            assert(image()==expected);
        }
    }
    draw_setup(0);draw_clear(true);
    draw_line_shaded(-10,0,10,0,3);
    for(int x=0;x<20;++x)assert(pixel(x,0)==(x<=10?green:0));
    draw_clear(true);draw_line_shaded(0,0,10,10,0);
    for(unsigned value:image())assert(value==0);
}

static void check_thin_circles()
{
    // Exercise the real pixel writers: rejected coverage must not disappear
    // into their printf diagnostics while a screenshot test still passes.
    FILE *diagnostics = tmpfile();
    assert(diagnostics);
    fflush(stdout);
    int saved_stdout = dup(STDOUT_FILENO);
    assert(saved_stdout >= 0);
    int result = dup2(fileno(diagnostics), STDOUT_FILENO);
    assert(result >= 0);
    for (int rotation = 0; rotation < 4; ++rotation) {
        draw_setup(rotation);
        int width = rotation % 2 ? hardware.height : hardware.width;
        int height = rotation % 2 ? hardware.width : hardware.height;
        for (int radius = 1; radius <= 128; ++radius) {
            draw_clear(true);
            draw_color(TEXT_COLOR);
            draw_circle(width/2, height/2, radius, 1);
            if (!rotation && radius < hardware.height/2) {
                unsigned white = hardware_is_rgb() ? 255 : 3;
                assert(pixel(width/2, height/2) == 0);
                assert(pixel(width/2+radius, height/2) == white);
                assert(pixel(width/2-radius, height/2) == white);
                assert(pixel(width/2, height/2+radius) == white);
                assert(pixel(width/2, height/2-radius) == white);
            }
            draw_circle(0, 0, radius, 1);
            draw_circle(width-1, height-1, radius, 1);
        }
    }
    fflush(stdout);
    long bytes = ftell(diagnostics);
    result = dup2(saved_stdout, STDOUT_FILENO);
    assert(result >= 0);
    close(saved_stdout);
    fclose(diagnostics);
    assert(bytes == 0 && "Circle renderer emitted out-of-range diagnostics");
    draw_setup(0);
}

int main(int argc, char **argv)
{
    const auto mono = hardware_defaults(2 * 1024 * 1024);
    const auto rgb = hardware_defaults(8 * 1024 * 1024);
    assert(mono.outputs[0].driver == output_driver::gpio && mono.outputs[0].pin == 11);
    assert(mono.outputs[7].pin == 14 && mono.expander_address == 0);
    assert(mono.spi_sck == 4 && mono.spi_mosi == 2 && mono.lcd_reset == 48);
    assert(mono.buzzer[0] == 12 && mono.buzzer[1] == 13);
    assert(rgb.outputs[0].driver == output_driver::tca9535 && rgb.expander_address == 0x24);
    assert(rgb.outputs[4].pin == 6 && rgb.outputs[6].pin == 4);
    assert(rgb.buzzer[0] == 4 && rgb.buzzer[1] == 8 && rgb.rgb_pclk == 21);
    assert(mono.rs422[0].tx == -1 && rgb.rs422[0].tx == -1);
    assert(mono.rs422[1].tx == 17 && mono.rs422[1].rx == 16 && !mono.rs422[1].enable);
    assert(rgb.rs422[1].tx == 17 && rgb.rs422[1].rx == 16 && rgb.rs422[1].enable == EXTIO_ENA_NMEA2);
    assert(mono.keys[1] == 6 && rgb.keys[1] == 6);
    assert(mono.i2c_sda == 40 && rgb.i2c_scl == 41);
    assert(hardware_defaults(0).display == display_driver::jlx256160);

    hardware = argc > 1 && std::strcmp(argv[1], "rgb") == 0 ? rgb : mono;
    draw_setup(0);
    const auto allocated = framebuffer;
    draw_setup(2);
    assert(framebuffer == allocated);
    draw_setup(0);
    const unsigned white = hardware_is_rgb() ? 255 : 3;
    // Check packed-pixel edges, narrow rectangles, and untouched neighbours.
    for (int x = 0; x < 8; ++x) {
        for (int width = 1; width < 10; ++width) {
            draw_clear(true);
            draw_color(TEXT_COLOR);
            draw_box(x, 2, width, 1);
            for (int i = 0; i < 20; ++i)
                assert(pixel(i, 2) == (i >= x && i < x + width ? white : 0));
            draw_box(x, 2, width, 1, true);
            for (int i = 0; i < 20; ++i) assert(pixel(i, 2) == 0);
        }
    }
    draw_clear(true);
    draw_color(TEXT_COLOR);
    draw_box(hardware.width-1, hardware.height-1, 1, 1);
    assert(pixel(hardware.width-1, hardware.height-1) == white);
    draw_clear(true);
    draw_color(GAUGE_DIAL_COLOR);
    draw_box(0, 0, 1, 1);
    assert(pixel(0, 0) == (hardware_is_rgb() ? scheme_color(0,GAUGE_DIAL_COLOR) : 3));
    // Large circles take different paths for packed grayscale and RGB332.
    draw_circle(hardware.width/2, hardware.height/2, 35, 4);
    draw_circle(0, 0, 40, 3);
    draw_triangle(-10, 0, 30, 50, 10, -10);
    int font_height = hardware_is_rgb() ? 30 : 13;
    assert(draw_set_font(font_height));
    draw_text(5, 5, "MFD 123");
    int numeric_height=1000;
    assert(draw_set_font(numeric_height,"126"));
    const int numeric_width=draw_text_width("126");
    for (const std::string value : {"standby","12.7V","compass"}) {
        int text_height=1000;
        assert(draw_set_font(text_height,value) && text_height<=numeric_height);
        for (char c : value) assert(draw_text_width(std::string(1,c))>0);
    }
    int restored_height=1000;
    assert(draw_set_font(restored_height,"126") && restored_height==numeric_height);
    assert(draw_text_width("126")==numeric_width);
    check_rotated_text();
    check_rotated_thick_lines();
    check_rotated_boxes();
    check_shaded_lines();
    check_thin_circles();
    check_color_schemes();
    free(framebuffer);
}
