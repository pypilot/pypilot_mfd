/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#include "draw.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <vector>

extern uint8_t *framebuffer;
using Triangle=std::array<int16_t,6>;
static std::vector<uint8_t> storage,marks;
static std::array<int32_t,6> physical;
static int winding;
static size_t fill_pixels,edge_pixels,cases;
static void require(bool ok,const char *message) {if(!ok)throw std::runtime_error(message);}
static bool fully_inside(int x,int y) {
    for(int i=0;i<3;++i)for(int ox:{-8,8})for(int oy:{-8,8}) {
        const int j=(i+1)%3;
        const int64_t e=int64_t(physical[2*j]-physical[2*i])*(y*16+oy-physical[2*i+1])
                       -int64_t(physical[2*j+1]-physical[2*i+1])*(x*16+ox-physical[2*i]);
        if(e*winding<0)return false;
    }
    return true;
}
static void observe(bool scanline,int x,int y,int count) {
    require(x>=0 && y>=0 && y<hardware.height && count>0 && x+count<=hardware.width,"Unclipped framebuffer write");
    if(scanline) {
        require(fully_inside(x,y)&&fully_inside(x+count-1,y),"Scanline touched a partially covered/outside pixel");
        fill_pixels+=count;
    } else {
        require(count==1&&!fully_inside(x,y),"Boundary writer touched a fully covered pixel");
        ++edge_pixels;
    }
    for(int i=0;i<count;++i) {
        auto &mark=marks[y*hardware.width+x+i];
        require(!mark,"Triangle wrote a pixel more than once (edge/fill or corner overlap)");
        mark=scanline?2:1;
    }
}
static void set_geometry(const Triangle &t,int rot) {
    for(int i=0;i<3;++i) {
        int32_t x=t[2*i],y=t[2*i+1];
        if(rot==1){physical[2*i]=(hardware.width-1)*16-y;physical[2*i+1]=x;}
        else if(rot==2){physical[2*i]=(hardware.width-1)*16-x;physical[2*i+1]=(hardware.height-1)*16-y;}
        else if(rot==3){physical[2*i]=y;physical[2*i+1]=(hardware.height-1)*16-x;}
        else {physical[2*i]=x;physical[2*i+1]=y;}
    }
    const int64_t area=int64_t(physical[2]-physical[0])*(physical[5]-physical[1])-int64_t(physical[3]-physical[1])*(physical[4]-physical[0]);
    winding=(area>0)-(area<0);
}
static void guard_check() {
    for(int i=0;i<16;++i)require(storage[i]==0xa5 && storage[storage.size()-1-i]==0xa5,"Framebuffer guard overwritten");
}
static bool split_edges_started;
static std::vector<uint8_t> split_fill;
static std::vector<unsigned> split_rows;
static size_t split_overlap;
static bool center_inside(int x,int y) {
    for(int i=0;i<3;++i) {
        const int j=(i+1)%3;
        const int64_t dx=physical[2*j]-physical[2*i],dy=physical[2*j+1]-physical[2*i+1];
        const int64_t e=dx*(y*16-physical[2*i+1])-dy*(x*16-physical[2*i]);
        // Q16 accumulated crossings can differ by less than 1/32 pixel.
        if(2*e*winding < -(std::abs(dx)+std::abs(dy)))return false;
    }
    return true;
}
static void observe_split(bool scanline,int x,int y,int count) {
    require(x>=0&&y>=0&&y<hardware.height&&count>0&&x+count<=hardware.width,"Split trial wrote outside framebuffer");
    if(scanline) {
        require(!split_edges_started,"Split trial filled scanlines after starting its edges");
        require(++split_rows[y]==1,"Upper/lower split filled a row twice");
        require(center_inside(x,y)&&center_inside(x+count-1,y),"Split scanline extends outside triangle");
    } else if(!split_edges_started) {
        split_edges_started=true;
        split_fill.assign(framebuffer,framebuffer+(storage.size()-32));
    }
    for(int i=0;i<count;++i) {
        auto &mark=marks[y*hardware.width+x+i];
        if(mark)++split_overlap;
        mark|=scanline?2:1; // overlap is intentional in this experiment
    }
}
static void check_split(const Triangle &t,int rot) {
    draw_setup(rot);set_geometry(t,rot);draw_clear(true);draw_color(TEXT_COLOR);
    const size_t bytes=storage.size()-32;
    std::fill(marks.begin(),marks.end(),0);split_rows.assign(hardware.height,0);
    split_edges_started=false;split_fill.clear();
    draw_observe_writes(observe_split);
    draw_triangle_split_fixed16(t[0],t[1],t[2],t[3],t[4],t[5]);
    draw_observe_writes(nullptr);guard_check();
    const std::vector<uint8_t> result(framebuffer,framebuffer+bytes);
    if(!split_edges_started)split_fill=result;
    if(!winding) {
        require(std::all_of(marks.begin(),marks.end(),[](uint8_t v){return !v;}),"Degenerate split triangle drew pixels");
        return;
    }
    // Check sampled interiors and every split-adjacent row for holes.
    std::array<int,3> ys={physical[1],physical[3],physical[5]};std::sort(ys.begin(),ys.end());
    const int mid=int(std::ceil(ys[1]/16.));
    for(int y=0;y<hardware.height;++y) {
        if(y%11 && std::abs(y-mid)>1)continue;
        for(int x=0;x<hardware.width;x+=7)
            if(fully_inside(x,y))require(marks[y*hardware.width+x]&2,"Hole in split scanline interior");
    }
    // Replay the SAME line primitive onto the captured fill. No extra edge on
    // the internal split, no substituted AA algorithm, and no double rotation.
    std::memcpy(framebuffer,split_fill.data(),bytes);
    std::array<int,3> order={0,1,2};
    std::sort(order.begin(),order.end(),[](int a,int b){return physical[2*a+1]<physical[2*b+1] ||
        (physical[2*a+1]==physical[2*b+1] && physical[2*a]<physical[2*b]);});
    auto edge=[&](int a,int b){a=order[a];b=order[b];draw_line_fixed16(t[2*a],t[2*a+1],t[2*b],t[2*b+1]);};
    edge(0,1);edge(1,2);edge(0,2);
    require(result==std::vector<uint8_t>(framebuffer,framebuffer+bytes),"Split trial does not match fill then three fractional edges");
    draw_clear(true);draw_color(TEXT_COLOR);
    draw_triangle_split_fp(t[0]/16.f,t[1]/16.f,t[2]/16.f,t[3]/16.f,t[4]/16.f,t[5]/16.f);
    require(result==std::vector<uint8_t>(framebuffer,framebuffer+bytes),"Split float wrapper differs");
    draw_clear(true);draw_color(TEXT_COLOR);
    draw_triangle_split_fixed16(t[4],t[5],t[2],t[3],t[0],t[1]);
    require(result==std::vector<uint8_t>(framebuffer,framebuffer+bytes),"Split vertex ordering changed the result");guard_check();
}

static void check(const Triangle &t,int rot) {
    draw_setup(rot);draw_clear(true);draw_color(cases%3==0?TEXT_COLOR:cases%3==1?GAUGE_DIAL_COLOR:GAUGE_RING_COLOR);
    set_geometry(t,rot);
    const size_t bytes=hardware.width*hardware.height/(hardware_is_rgb()?1:4);
    // Nonblack background also checks packed mono masks and existing blending.
    std::vector<uint8_t> background(bytes);
    for(size_t i=0;i<bytes;++i)background[i]=uint8_t((i*73+cases*17)^(i>>7));
    auto render=[&](std::initializer_list<unsigned> passes) {
        std::memcpy(framebuffer,background.data(),bytes);std::fill(marks.begin(),marks.end(),0);
        draw_observe_writes(observe);
        for(unsigned pass:passes) {
            if(!pass)draw_triangle_fixed16(t[0],t[1],t[2],t[3],t[4],t[5]);
            else draw_triangle_fixed16_pass(t[0],t[1],t[2],t[3],t[4],t[5],pass);
        }
        draw_observe_writes(nullptr);guard_check();
        if(!winding)require(marks==std::vector<uint8_t>(marks.size(),0),"Zero-area triangle wrote pixels");
        return std::vector<uint8_t>(framebuffer,framebuffer+bytes);
    };
    const auto combined=render({0}),ownership=marks;
    require(combined==render({1,2}),"Edges-then-fill differs from combined traversal");
    require(ownership==marks,"Pass split changed pixel ownership");
    require(combined==render({2,1}),"Fill-then-edges differs from edges-then-fill");
    require(ownership==marks,"Reordering changed pixel ownership");
    auto reversed=t;std::swap(reversed[0],reversed[4]);std::swap(reversed[1],reversed[5]);
    std::memcpy(framebuffer,background.data(),bytes);
    draw_triangle_fixed16(reversed[0],reversed[1],reversed[2],reversed[3],reversed[4],reversed[5]);
    require(combined==std::vector<uint8_t>(framebuffer,framebuffer+bytes),"Winding changed coverage");
    check_split(t,rot);
    ++cases;
}
static unsigned level(int x,int y) {
    const int i=y*hardware.width+x;
    return hardware_is_rgb()?framebuffer[i]>>5:(framebuffer[i/4]>>(2*(i%4)))&3;
}
static unsigned quantize(float f) {unsigned g=unsigned(std::clamp(f,0.f,1.f)*7+.5f);return hardware_is_rgb()?g:g>>1;}
int main(int argc,char **argv) {
    try {
        bool mono=false;for(int i=1;i<argc;++i){std::string arg=argv[i];if(arg=="--mono")mono=true;else require(arg=="--rgb","Use --mono or --rgb");}
        hardware=hardware_defaults((mono?2:8)*1024*1024);draw_setup(0);
        const size_t bytes=hardware.width*hardware.height/(mono?4:1);
        free(framebuffer);storage.assign(bytes+32,0xa5);framebuffer=storage.data()+16;
        marks.resize(hardware.width*hardware.height);
        const Triangle triangles[]={
            {160,160,1600,160,160,1600},{168,168,1608,168,168,1608},
            {162,167,1587,169,166,1597},{0,0,1280,320,960,1120},
            {-1024,128,1280,-640,240,1600},{-32768,-32768,32767,-32768,0,32767},
            {-32768,32767,32767,-32768,0,0},{160,321,1600,322,800,329},
            {321,160,322,1600,329,800},{-400,-400,-320,-160,-160,-320},
            {160,160,320,320,480,480},{161,162,161,162,161,162},
            {160,160,161,161,162,160},{160,160,1600,160,1600,161}
        };
        for(int rot=0;rot<4;++rot) {
            for(const auto &t:triangles)check(t,rot);
            const float w=rot%2?hardware.height:hardware.width,h=rot%2?hardware.width:hardware.height;
            for(int k=0;k<32;++k) {
                const float angle=k*.19634954085f,r=std::min(w,h)*.38f,s=sinf(angle),c=cosf(angle);
                const float px[3]={r,-r*.6f,-r*.6f},py[3]={0,r*.3f,-r*.3f};Triangle t;
                for(int i=0;i<3;++i){t[2*i]=int16_t(lroundf((w*.5f+.25f+c*px[i]-s*py[i])*16));t[2*i+1]=int16_t(lroundf((h*.5f+.125f+s*px[i]+c*py[i])*16));}
                check(t,rot);
            }
        }
        draw_setup(0);draw_clear(true);draw_color(TEXT_COLOR);
        draw_triangle_fixed16(160,160,1600,160,160,1600);
        require(level(30,10)==quantize(.5f)&&level(10,30)==quantize(.5f),"Edge is an outline rather than half coverage");
        require(level(10,10)==quantize(.25f),"Two edges did not combine into quarter coverage at vertex");
        require(!level(30,9)&&level(30,11)==quantize(1),"Filled boundary has a halo or missing interior");
        require(level(55,55)==quantize(.5f)&&!level(56,55),"Diagonal boundary area is wrong");guard_check();
        std::cout<<(mono?"Mono":"RGB332")<<": PASS "<<cases<<" triangles in all rotations; "<<edge_pixels
                 <<" boundary and "<<fill_pixels<<" scanline writes audited. No duplicates; exact full-pixel ownership; both pass orders identical. Split trial passed fill/edge ordering, seam, clipping and edge replay checks ("<<split_overlap<<" overlapping writes observed).\n";
        return 0;
    } catch(const std::exception &e) {draw_observe_writes(nullptr);std::cerr<<"FAIL: "<<e.what()<<" (case "<<cases<<")\n";return 1;}
}
