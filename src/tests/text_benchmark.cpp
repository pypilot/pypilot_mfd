/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#include "text_benchmark.h"
#include <algorithm>
#include <cmath>

namespace {
struct pose { float x,y;int ix,iy;int16_t qx,qy; };
struct text_case { const std::string *text;pose positions[64]; };
void integer_draw(const void *context,unsigned i) {
    const auto &c=*static_cast<const text_case*>(context);const auto &p=c.positions[i&63];
    draw_text(p.ix,p.iy,*c.text);
}
void fixed_draw(const void *context,unsigned i) {
    const auto &c=*static_cast<const text_case*>(context);const auto &p=c.positions[i&63];
    draw_text_fixed16(p.qx,p.qy,*c.text);
}
void previous_draw(const void *context,unsigned i) {
    const auto &c=*static_cast<const text_case*>(context);const auto &p=c.positions[i&63];
    draw_text_previous_fixed16(p.qx,p.qy,*c.text);
}
void float_draw(const void *context,unsigned i) {
    const auto &c=*static_cast<const text_case*>(context);const auto &p=c.positions[i&63];
    draw_text_fp(p.x,p.y,*c.text);
}
}
void graphics_text_preview(float angle,bool fractional,int font_height,const std::string &text,int rotation)
{
    draw_setup(rotation);draw_clear(true);draw_color(TEXT_COLOR);
    const int w=rotation%2?hardware.height:hardware.width,h=rotation%2?hardware.width:hardware.height;
    int label=hardware_is_rgb()?14:8;draw_set_font(label);
    draw_text(3,2,fractional?"fractional":"integer");
    draw_set_font(font_height,text);
    const int tw=draw_text_width(text),th=draw_text_height(text);
    const float radius=std::max(0.f,std::min({(w-tw)*.5f-6,(h-label-4-th)*.5f-6,hardware_is_rgb()?60.f:28.f}));
    const float x=(w-tw)*.5f+radius*cosf(angle),y=label+4+(h-label-4-th)*.5f+radius*sinf(angle);
    if(fractional)draw_text_fp(x,y,text);else draw_text(int(lroundf(x)),int(lroundf(y)),text);
}
void graphics_text_benchmark(FILE *out,graphics_benchmark_options options,int rotation,const std::string &text,int requested_font)
{
    draw_setup(rotation);
    const int w=rotation%2?hardware.height:hardware.width,h=rotation%2?hardware.width:hardware.height;
    text_case scene{};scene.text=&text;
    fprintf(out,"font,width,height,rotation,integer_us,previous_fractional_us,cached_fractional_us,float_us\n");
    int previous_font=-1;
    const int sizes[]={8,14,24,42,82,134,200,340};
    const int count=requested_font?1:int(sizeof sizes/sizeof *sizes);
    for(int i=0;i<count;++i) {
        const int requested=requested_font?requested_font:sizes[i];
        int font=requested;if(!draw_set_font(font,text) || font==previous_font)continue;
        previous_font=font;
        const int tw=draw_text_width(text),th=draw_text_height(text);
        // Keep the complete string and interpolation fringe onscreen: no
        // misleading large-font speedup from clipping most of the glyphs.
        if(!tw || !th || tw+10>w || th+10>h)continue;
        for(int i=0;i<64;++i) {
            const float angle=.173f+i*6.28318530718f/64;
            const float x=(w-tw)*.5f+.25f+3.25f*cosf(angle),y=(h-th)*.5f+.25f+3.25f*sinf(angle);
            scene.positions[i]={x,y,int(lroundf(x)),int(lroundf(y)),int16_t(lroundf(x*16)),int16_t(lroundf(y*16))};
        }
        const graphics_benchmark_job jobs[]={{integer_draw,&scene,64},{previous_draw,&scene,64},{fixed_draw,&scene,64},{float_draw,&scene,64}};
        double us[4];graphics_benchmark_measure(jobs,4,us,options);
        fprintf(out,"%d,%d,%d,%d,%.3f,%.3f,%.3f,%.3f\n",font,tw,th,rotation,us[0],us[1],us[2],us[3]);fflush(out);
    }
}

void graphics_text_cache_benchmark(FILE *out,graphics_benchmark_options options,int rotation,const std::string &text,int requested_font)
{
    draw_setup(rotation);
    const int w=rotation%2?hardware.height:hardware.width,h=rotation%2?hardware.width:hardware.height;
    const int sizes[]={8,10,12,14,24,42,82,134,200,340};
    fprintf(out,"font,width,height,rotation,cold_integer_us,warm_integer_us,warm_fractional_us\n");
    for(int i=0;i<(requested_font?1:int(sizeof sizes/sizeof *sizes));++i) {
        int font=requested_font?requested_font:sizes[i];
        if(!draw_set_font(font,text))continue;
        const int tw=draw_text_width(text),th=draw_text_height(text);
        if(!tw || !th || tw+10>w || th+10>h)continue;
        text_case scene{};scene.text=&text;
        for(int p=0;p<64;++p)scene.positions[p]={4.3125f,4.4375f,4,4,69,71};
        double cold[5];const unsigned count=options.iterations?options.iterations:64;
        for(int trial=0;trial<5;++trial) {
            double elapsed=0;draw_clear(true);draw_color(TEXT_COLOR);
            for(unsigned n=0;n<count;++n) {
                draw_reset_glyph_cache();
                if(!(n%16))graphics_benchmark_pause();
                const double start=graphics_benchmark_time_us();integer_draw(&scene,n);
                elapsed+=graphics_benchmark_time_us()-start;
            }
            cold[trial]=elapsed/count;
        }
        std::sort(cold,cold+5);
        const graphics_benchmark_job jobs[]={{integer_draw,&scene,64},{fixed_draw,&scene,64}};
        double warm[2];graphics_benchmark_measure(jobs,2,warm,options);
        fprintf(out,"%d,%d,%d,%d,%.3f,%.3f,%.3f\n",font,tw,th,rotation,cold[2],warm[0],warm[1]);fflush(out);
    }
}
