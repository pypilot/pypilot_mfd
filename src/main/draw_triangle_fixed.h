/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#pragma once
#include <array>

// Private implementation, included after the Q4 line helpers. A signed edge
// error is positive INSIDE the triangle: E(x+1,y)=E+A, E(x,y+1)=E+B.
// Unlike an AA stroke, coverage is 1/2 on the edge, 1 inside and 0 outside.
namespace draw_triangle_detail {
using draw_fixed_detail::point;
using draw_fixed_detail::floor_div;
using draw_fixed_detail::ceil_div;
using draw_fixed_detail::absval;
constexpr int bits=17,one=1<<bits;

// A unit pixel cut by one straight edge. Normalize the larger normal
// component to 1, and tabulate the smaller one in 1/16 steps. Index the
// signed edge error at 1/64 pixel precision. Store the OUTSIDE fraction in
// 1/256 units; mirroring before shade quantization keeps 50/50 symmetric.
// For major=64, minor=4*slope, the area is linear in the middle, quadratic
// at the corners. This replaces per-boundary-pixel divisions/square roots.
constexpr std::array<uint8_t,17*65> make_edge_table() {
    std::array<uint8_t,17*65> table{};
    for(int slope=0;slope<=16;++slope)for(int d=0;d<=64;++d) {
        const int radius=32+2*slope,flat=32-2*slope;
        int area=0;
        if(d<radius) {
            if(d<=flat)area=128-4*d;
            else {const int t=radius-d;area=(t*t+slope)/(2*slope);}
        }
        table[slope*65+d]=uint8_t(area);
    }
    return table;
}
inline constexpr auto edge_table=make_edge_table();

// A ceil/floor row intersection, stepped with a carried division remainder.
// Divisions occur only in setup, even for nearly horizontal edges.
struct bound {
    int32_t value=0,remainder=0,step=0,step_remainder=0,denominator=1;
    void init(int64_t numerator,int32_t divisor,int32_t increment,bool ceiling) {
        denominator=divisor;
        if(ceiling)numerator+=divisor-1;
        value=int32_t(floor_div(numerator,int64_t(divisor)));
        remainder=int32_t(numerator-int64_t(value)*divisor);
        step=floor_div(increment,divisor);step_remainder=increment-step*divisor;
    }
    __attribute__((always_inline)) void advance() {
        value+=step;remainder+=step_remainder;
        if(remainder>=denominator){++value;remainder-=denominator;}
    }
};
inline int32_t round_div(int64_t n,int64_t d) {
    return int32_t(n>=0?(n+d/2)/d:-((-n+d/2)/d));
}
struct edge {
    int32_t a,b,error,radius;
    const uint8_t *curve;
    bound outer,inner;
    void init(point<int32_t> p,point<int32_t> q,int y) {
        const int32_t raw_a=p.y-q.y,raw_b=q.x-p.x;
        const int32_t major=std::max(absval(raw_a),absval(raw_b));
        a=round_div(int64_t(raw_a)*one,major);
        b=round_div(int64_t(raw_b)*one,major);
        const int64_t cross=-int64_t(raw_a)*p.x+int64_t(raw_b)*(y*16-p.y);
        error=round_div(cross*one,int64_t(major)*16);
        radius=(absval(a)+absval(b)+1)/2;
        const int slope=(std::min(absval(a),absval(b))*16+one/2)>>bits;
        curve=edge_table.data()+slope*65;
        // Ownership uses the EXACT Q4 half-planes, not the rounded Q17
        // coverage coefficients. Every scanline pixel is wholly inside.
        const int32_t margin=8*(absval(raw_a)+absval(raw_b));
        if(raw_a>0) {
            outer.init(-margin-cross,16*raw_a,-16*raw_b,true);
            inner.init(margin-cross,16*raw_a,-16*raw_b,true);
        } else if(raw_a<0) {
            outer.init(cross+margin,-16*raw_a,16*raw_b,false);
            inner.init(cross-margin,-16*raw_a,16*raw_b,false);
        }
    }
    __attribute__((always_inline)) void advance() {
        error+=b;
        if(a){outer.advance();inner.advance();}
    }
};

// At vertices (or in thin triangles) multiple edges cut the same pixel.
// Clip only that one pixel, combining all active edges BEFORE its sole write.
// Coordinates are local Q8, bounded to [-128,128]; all products/divisions
// here fit 32 bits. No large-coordinate polygon arithmetic in the pixel loop.
struct local_point { int x,y; };
inline int round_shift(int32_t n) {
    return n<0 ? -int((-n+(1<<(bits-9)))>>(bits-8)) : int((n+(1<<(bits-9)))>>(bits-8));
}
inline int local_div(int n,int d) {
    if(d<0){d=-d;n=-n;}
    return n<0 ? -((-n+d/2)/d) : (n+d/2)/d;
}
inline uint8_t corner_coverage(const edge *edges,const int32_t *values,unsigned mask) {
    local_point vertices[8]={{-128,-128},{128,-128},{128,128},{-128,128}},output[8];
    int count=4;
    for(int i=0;i<3;++i) {
        if(!(mask&(1u<<i)))continue;
        const int a=round_shift(edges[i].a),b=round_shift(edges[i].b),e=round_shift(values[i])*256;
        local_point previous=vertices[count-1];
        int pd=e+a*previous.x+b*previous.y,n=0;
        for(int j=0;j<count;++j) {
            const local_point next=vertices[j];const int nd=e+a*next.x+b*next.y;
            if((pd>=0)!=(nd>=0)) {
                output[n++]={previous.x+local_div((next.x-previous.x)*pd,pd-nd),
                             previous.y+local_div((next.y-previous.y)*pd,pd-nd)};
            }
            if(nd>=0)output[n++]=next;
            previous=next;pd=nd;
        }
        if(n<3)return 0;
        count=n;for(int j=0;j<count;++j)vertices[j]=output[j];
    }
    int area=0;
    for(int i=2;i<count;++i)
        area+=(vertices[i-1].x-vertices[0].x)*(vertices[i].y-vertices[0].y)
             -(vertices[i-1].y-vertices[0].y)*(vertices[i].x-vertices[0].x);
    return uint8_t(std::min(7,(absval(area)*7+(1<<16))>>17));
}
__attribute__((always_inline)) inline uint8_t edge_coverage(const uint8_t *curve,int32_t error) {
    const int index=std::min<int32_t>(64,(absval(error)+(one/128))>>(bits-6));
    const unsigned small=curve[index];
    const unsigned fraction=error<0?small:256-small;
    return uint8_t((fraction*(GRAYS-1)+128)>>8);
}
}

template<bool RGB> template<unsigned Passes>
void renderer<RGB>::draw_triangle_fixed16(int16_t ax,int16_t ay,int16_t bx,int16_t by,int16_t cx,int16_t cy)
{
    using namespace draw_fixed_detail;
    static_assert(Passes>0 && Passes<=3,"Select boundary, interior, or both");
    point<int32_t> p[3]={{ax,ay},{bx,by},{cx,cy}};
    auto less=[](point<int32_t> a,point<int32_t> b){return a.x<b.x || (a.x==b.x && a.y<b.y);};
    if(less(p[1],p[0]))std::swap(p[1],p[0]);
    if(less(p[2],p[1]))std::swap(p[2],p[1]);
    if(less(p[1],p[0]))std::swap(p[1],p[0]);
    const int64_t area=int64_t(p[1].x-p[0].x)*(p[2].y-p[0].y)-int64_t(p[1].y-p[0].y)*(p[2].x-p[0].x);
    if(!area)return; // A filled zero-area triangle has no coverage, not an outline.
    if(area<0)std::swap(p[1],p[2]);
    for(auto &v:p)rotate(v,width,height);
    const int top=int(std::max<int32_t>(0,ceil_div<int32_t>(std::min({p[0].y,p[1].y,p[2].y})-8,16)));
    const int bottom=int(std::min<int32_t>(height-1,floor_div<int32_t>(std::max({p[0].y,p[1].y,p[2].y})+8,16)));
    if(top>bottom)return;
    draw_triangle_detail::edge edges[3];
    for(int i=0;i<3;++i)edges[i].init(p[i],p[(i+1)%3],top);
    const uint8_t solid=palette[color][GRAYS-1];
    for(int y=top;y<=bottom;++y) {
        int32_t first=0,last=width-1;
        bool visible=true;
        for(const auto &e:edges) {
            if(e.a>0)first=std::max(first,e.outer.value);
            else if(e.a<0)last=std::min(last,e.outer.value);
            else if(e.error<=-e.radius)visible=false;
        }
        if(visible)for(int x=int(first);x<=last;) {
            // The three exact inner half-plane crossings partition a row into
            // at most four runs. Determine ownership ONCE per run, rather than
            // asking about all three edges for every boundary pixel.
            int32_t end=last;unsigned mask=0;int selected=0;
            for(int i=0;i<3;++i) {
                const auto &e=edges[i];bool partial=false;
                if(e.a>0) {
                    if(x<e.inner.value){partial=true;end=std::min(end,e.inner.value-1);}
                } else if(e.a<0) {
                    if(x<=e.inner.value)end=std::min(end,e.inner.value);
                    else partial=true;
                } else partial=e.error<e.radius;
                if(partial){mask|=1u<<i;selected=i;}
            }
            if(!mask) {
                if constexpr (Passes&2)draw_scanline(x,y,solid,int(end-x+1));
            } else if constexpr (Passes&1) {
                if(!(mask&(mask-1))) {
                    const auto &e=edges[selected];int32_t value=e.error+e.a*x;
                    for(int px=x;px<=end;++px,value+=e.a) {
                        const uint8_t c=draw_triangle_detail::edge_coverage(e.curve,value);
                        if(c>=(RGB?1:2))putpixel(px,y,c);
                    }
                } else {
                    int32_t values[3];for(int i=0;i<3;++i)values[i]=edges[i].error+edges[i].a*x;
                    for(int px=x;px<=end;++px) {
                        const uint8_t c=draw_triangle_detail::corner_coverage(edges,values,mask);
                        if(c>=(RGB?1:2))putpixel(px,y,c);
                        for(int i=0;i<3;++i)values[i]+=edges[i].a;
                    }
                }
            }
            x=int(end)+1;
        }
        for(auto &e:edges)e.advance();
    }
}

#ifdef MFD_TRIANGLE_AUDIT
template<bool RGB>
static void triangle_pass(int16_t x0,int16_t y0,int16_t x1,int16_t y1,int16_t x2,int16_t y2,unsigned pass) {
    switch(pass) {
    case 1:renderer<RGB>::template draw_triangle_fixed16<1>(x0,y0,x1,y1,x2,y2);break;
    case 2:renderer<RGB>::template draw_triangle_fixed16<2>(x0,y0,x1,y1,x2,y2);break;
    case 3:renderer<RGB>::template draw_triangle_fixed16<3>(x0,y0,x1,y1,x2,y2);break;
    }
}
void draw_triangle_fixed16_pass(int16_t x0,int16_t y0,int16_t x1,int16_t y1,int16_t x2,int16_t y2,unsigned passes) {
    if(hardware_is_rgb())triangle_pass<true>(x0,y0,x1,y1,x2,y2,passes);
    else triangle_pass<false>(x0,y0,x1,y1,x2,y2,passes);
}
#endif
