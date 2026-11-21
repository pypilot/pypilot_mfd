/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#pragma once

// Experimental counterpart to the original upper/lower triangle rasterizer.
// Ordinary scanlines first, then the existing optimized Q4 lines on the three
// outside edges. Overlap and the outline-style appearance are intentional.
namespace draw_triangle_split_detail {
using draw_fixed_detail::point;
using draw_fixed_detail::floor_div;
using draw_fixed_detail::ceil_div;
constexpr int accumulator_scale=1<<16;
struct vertex {point<int16_t> logical;point<int32_t> physical;};
struct crossing {
    int32_t x,step;
    void init(point<int32_t> a,float slope,int first,bool multiple_rows) {
        const float start=float(a.x)/16+(float(first)*16-a.y)*(slope/16);
        x=int32_t(start*accumulator_scale);
        // Very short, nearly horizontal edges may have enormous slopes, but
        // cannot meet two integer rows. Never convert that unused step to int.
        step=multiple_rows?int32_t(slope*accumulator_scale):0;
    }
    int column() const {return int(floor_div<int32_t>(x,accumulator_scale));}
};
}

template<bool RGB>
void renderer<RGB>::draw_triangle_split_fixed16(int16_t ax,int16_t ay,int16_t bx,int16_t by,int16_t cx,int16_t cy)
{
    using namespace draw_triangle_split_detail;
    vertex v[3]={{{ax,ay},{ax,ay}},{{bx,by},{bx,by}},{{cx,cy},{cx,cy}}};
    for(auto &p:v)draw_fixed_detail::rotate(p.physical,width,height);
    auto less=[](const vertex &a,const vertex &b) {
        return a.physical.y<b.physical.y || (a.physical.y==b.physical.y && a.physical.x<b.physical.x);
    };
    if(less(v[1],v[0]))std::swap(v[1],v[0]);
    if(less(v[2],v[1]))std::swap(v[2],v[1]);
    if(less(v[1],v[0]))std::swap(v[1],v[0]);
    const auto a=v[0].physical,b=v[1].physical,c=v[2].physical;
    const int64_t area=int64_t(b.x-a.x)*(c.y-a.y)-int64_t(b.y-a.y)*(c.x-a.x);
    if(!area)return;
    const uint8_t solid=palette[color][GRAYS-1];
    const float long_slope=float(c.x-a.x)/float(c.y-a.y);
    auto half=[&](point<int32_t> short_a,point<int32_t> short_b,int first,int last) {
        first=std::max(first,0);last=std::min(last,height-1);
        if(first>last)return;
        const float short_slope=float(short_b.x-short_a.x)/float(short_b.y-short_a.y);
        crossing l,r;l.init(a,long_slope,first,last>first);r.init(short_a,short_slope,first,last>first);
        if(area<0)std::swap(l,r);
        // Like the original, fill (left,right]. Q16 accumulators avoid two
        // floating conversions per row and keep negative clipping well-defined.
        for(int y=first;y<=last;++y,l.x+=l.step,r.x+=r.step) {
            const int left=l.column()+1,right=r.column();
            draw_scanline(left,y,solid,right-left+1);
        }
    };
    const int first=int(ceil_div<int32_t>(a.y,16)),last=int(floor_div<int32_t>(c.y,16));
    if(a.y==b.y)half(b,c,first,last);
    else if(b.y==c.y)half(a,b,first,last);
    else {
        const int middle=int(ceil_div<int32_t>(b.y,16));
        half(a,b,first,middle-1);
        half(b,c,middle,last); // split row is filled only once
    }
    // Keep logical Q4 coordinates for the line routines: they apply rotation
    // themselves, and a rotated offscreen point may exceed signed 12.4 range.
    auto edge=[&](int i,int j) {
        const auto p=v[i].logical,q=v[j].logical;
        draw_line_fixed16(p.x,p.y,q.x,q.y);
    };
    edge(0,1);edge(1,2);edge(0,2); // long edge once; no line on the internal split
}

void draw_triangle_split_fixed16(int16_t x0,int16_t y0,int16_t x1,int16_t y1,int16_t x2,int16_t y2)
{
    if(hardware_is_rgb())renderer<true>::draw_triangle_split_fixed16(x0,y0,x1,y1,x2,y2);
    else renderer<false>::draw_triangle_split_fixed16(x0,y0,x1,y1,x2,y2);
}
