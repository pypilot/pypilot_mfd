/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#pragma once
#include <algorithm>
#include <cstdint>
#include <type_traits>

// Private renderer implementations, included by draw.cpp. Inputs are Q4;
// Rational edge remainders / Q17 shade errors retain traversal precision.
// No heap allocation. The line loop has no per-pixel division and uses
// floating-point setup like the original integer draw_line. Triangle edges
// use integer walking; their corner-only coverage intersections need division.
namespace draw_fixed_detail {
constexpr int scale=DRAW_FIXED_SCALE;
constexpr int line_shade_bits=17;
constexpr int line_one_pixel=(GRAYS-1)<<line_shade_bits;
constexpr int line_half_shade=1<<(line_shade_bits-1);
constexpr int line_aa_limit=line_one_pixel-line_half_shade;
static_assert(GRAYS==8,"Endpoint thresholds below are for the eight-shade palette");
// round(7*(1-sqrt(squared)/16)), clamped to 0..7. Thresholds are
// floor((16*(7.5-shade)/7)^2), avoiding roots at the rounded endpoints.
inline uint8_t line_endpoint_shade(int squared) {
    if(squared<=64)return squared<=11 ? (squared<=1 ? 7 : 6) : (squared<=32 ? 5 : 4);
    return squared<=158 ? (squared<=105 ? 3 : 2) : (squared<=220 ? 1 : 0);
}

template<class T> struct point { T x,y; };
template<class T> T absval(T v) {return v<0 ? -v : v;}
template<class T> T floor_div(T n,T d) {T q=n/d;return q-(n%d<0);}
template<class T> T ceil_div(T n,T d) {return -floor_div(-n,d);}
template<class T> void rotate(point<T> &p,int w,int h) {
    const T x=p.x;
    switch (rotation) {
    case 1:p.x=T(w-1)*scale-p.y;p.y=x;break;
    case 2:p.x=T(w-1)*scale-p.x;p.y=T(h-1)*scale-p.y;break;
    case 3:p.x=p.y;p.y=T(h-1)*scale-x;break;
    }
}
}

template<bool RGB>
void renderer<RGB>::draw_line_fixed16(int16_t ax,int16_t ay,int16_t bx,int16_t by)
{
    using namespace draw_fixed_detail;
    point<int32_t> a={ax,ay},b={bx,by};rotate(a,width,height);rotate(b,width,height);
    const bool steep=absval(b.y-a.y)>absval(b.x-a.x);
    if (steep) {std::swap(a.x,a.y);std::swap(b.x,b.y);}
    if (a.x>b.x) std::swap(a,b);
    const int32_t dx=b.x-a.x,dy=b.y-a.y;
    const int major=steep?height:width;
    const int first=std::max<int32_t>(0,ceil_div<int32_t>(a.x-scale,scale));
    const int last=std::min<int32_t>(major-1,floor_div<int32_t>(b.x+scale,scale));
    if (first>last) return;

    auto raster=[&](auto steep_tag) {
        auto pixel=[&](int x,int y,uint8_t c) __attribute__((always_inline)) {
            if constexpr (decltype(steep_tag)::value) putpixel(y,x,c);
            else putpixel(x,y,c);
        };
        // Endpoint disks only cover a few pixels. Quantize squared Q4 distance
        // directly: no integer sqrt, 64-bit products or floating point per tip.
        auto endpoint=[&](int x,int y,point<int32_t> end) -> uint8_t {
            const int ex=x*scale-end.x,ey=y*scale-end.y;
            if (absval(ex)>=scale || absval(ey)>=scale) return 0;
            return line_endpoint_shade(ex*ex+ey*ey);
        };
        if (!dx) { // coincident endpoints; a vertical line was swapped above
            const int low=ceil_div<int32_t>(a.y-scale,scale),high=floor_div<int32_t>(a.y+scale,scale);
            for (int x=first;x<=last;++x) for (int y=low;y<=high;++y) {
                const uint8_t c=endpoint(x,y,a);if(c)pixel(x,y,c);
            }
            return;
        }

        // Same normalized perpendicular error as draw_line's
        // abs(err-dx+dy). One perpendicular pixel is seven shades in Q17,
        // so coverage is just an add/subtract and shift, with no per-pixel
        // multiplication. As in the original routine, sqrtf is setup only.
        const float norm=float(line_one_pixel)/sqrtf(float(dx)*dx+float(dy)*dy);
        const int32_t ex=int32_t(dx*norm+.5f),ey=int32_t(absval(dy)*norm+.5f);
        const int sy=dy<0 ? -1 : 1;
        // The entire signed-16 Q4 range is exactly representable here.
        // Fractional setup stays outside the 32-bit integer raster loop.
        const float exact_y=(float(a.y)+float(first*scale-a.x)*float(dy)/dx)/scale;
        int y=int(floorf(exact_y+.5f));
        const float phase=y-exact_y;
        const float initial=ex*sy*phase;
        int32_t error=int32_t(initial+(initial<0 ? -.5f : .5f));
        const int body_first=std::max<int32_t>(first,ceil_div<int32_t>(a.x+scale,scale));
        const int body_last=std::min<int32_t>(last,floor_div<int32_t>(b.x-scale,scale));
        int x=first;
        auto advance=[&]() __attribute__((always_inline)) {
            error-=ey;
            if (2*error < -ex) {error+=ex;y+=sy;}
            ++x;
        };
        auto cap_column=[&]() {
            auto cap_pixel=[&](int py,int32_t distance) {
                uint8_t c=uint8_t((line_one_pixel+line_half_shade-distance)>>line_shade_bits);
                if (x*scale<a.x+scale) {
                    const int rx=x*scale-a.x,ry=py*scale-a.y;
                    if (rx*ex+ry*sy*ey<0) c=endpoint(x,py,a);
                }
                if (x*scale>b.x-scale) {
                    const int rx=x*scale-b.x,ry=py*scale-b.y;
                    if (rx*ex+ry*sy*ey>0) c=endpoint(x,py,b);
                }
                if(c)pixel(x,py,c);
            };
            cap_pixel(y,absval(error));
            if(ex+error<=line_aa_limit)cap_pixel(y+sy,ex+error);
            if(ex-error<=line_aa_limit)cap_pixel(y-sy,ex-error);
            advance();
        };
        if (body_first>body_last) {
            while(x<=last)cap_column();
            return;
        }
        while(x<body_first)cap_column();
        // Major-axis Bresenham error walker: three candidate pixels maximum,
        // one minor-axis step maximum. All operations in this loop are 32-bit.
        for (;x<=body_last;advance()) {
            pixel(x,y,uint8_t((line_one_pixel+line_half_shade-absval(error))>>line_shade_bits));
            if(ex+error<=line_aa_limit)
                pixel(x,y+sy,uint8_t((line_one_pixel+line_half_shade-ex-error)>>line_shade_bits));
            if(ex-error<=line_aa_limit)
                pixel(x,y-sy,uint8_t((line_one_pixel+line_half_shade-ex+error)>>line_shade_bits));
        }
        while(x<=last)cap_column();
    };
    if (steep) raster(std::true_type{});else raster(std::false_type{});
}

#include "draw_triangle_fixed.h"

void draw_line_fixed16(int16_t x0,int16_t y0,int16_t x1,int16_t y1) {
    if(hardware_is_rgb())renderer<true>::draw_line_fixed16(x0,y0,x1,y1);
    else renderer<false>::draw_line_fixed16(x0,y0,x1,y1);
}
void draw_triangle_fixed16(int16_t x0,int16_t y0,int16_t x1,int16_t y1,int16_t x2,int16_t y2) {
    if(hardware_is_rgb())renderer<true>::draw_triangle_fixed16(x0,y0,x1,y1,x2,y2);
    else renderer<false>::draw_triangle_fixed16(x0,y0,x1,y1,x2,y2);
}
