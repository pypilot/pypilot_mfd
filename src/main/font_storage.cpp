/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#include "font_storage.h"
#ifndef MFD_FONT_DATA_HEADER
#define MFD_FONT_DATA_HEADER "fonts.h"
#endif
#include MFD_FONT_DATA_HEADER
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <vector>
#ifdef __linux__
#include <zlib.h>
#else
#include "miniz.h" // ESP32-S3 ROM implementation
#endif

namespace {
uint16_t u16(const uint8_t *p) { return uint16_t(p[0]) | (uint16_t(p[1])<<8); }
bool inflate_rle(const uint8_t *input,size_t length,uint8_t *output,size_t expected)
{
#ifdef __linux__
    z_stream stream{};
    if(inflateInit2(&stream,-15)!=Z_OK)return false;
    stream.next_in=const_cast<Bytef*>(input);stream.avail_in=length;
    stream.next_out=output;stream.avail_out=expected;
    const int status=inflate(&stream,Z_FINISH);
    const bool ok=status==Z_STREAM_END && stream.total_in==length && stream.total_out==expected;
    inflateEnd(&stream);return ok;
#else
    // Keep the ROM decoder's workspace off the display task's stack. The
    // glyph's small RLE output itself is the non-wrapping history buffer.
    auto *state=static_cast<tinfl_decompressor*>(calloc(1,sizeof(tinfl_decompressor)));
    if(!state)return false;
    tinfl_init(state);
    size_t in=length,out=expected;
    const auto status=tinfl_decompress(state,input,&in,output,output,&out,
                                      TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    free(state);
    return status==TINFL_STATUS_DONE && in==length && out==expected;
#endif
}
bool raster(const font &f,int code,const character &ch,uint8_t *output)
{
    const auto &g=f.raster[code-FONT_MIN];
    const size_t compressed=g.compressed_size&0x7fff;
    if(!compressed || !g.rle_size || g.offset>sizeof(raster_data) || compressed>sizeof(raster_data)-g.offset)return false;
    std::vector<uint8_t> decoded(g.rle_size);
    if(!inflate_rle(raster_data+g.offset,compressed,decoded.data(),decoded.size()))return false;
    const size_t area=size_t(ch.w)*ch.h;
    size_t pixel=0;
    for(size_t i=0;i<decoded.size();) {
        const unsigned v=decoded[i++],shade=v&7;
        size_t count;
        if(v&128) {
            if(i==decoded.size())return false;
            count=(unsigned(decoded[i++])+1)*16+((v&120)>>3);
        } else count=(v>>3)+1;
        if(count>area-pixel)return false;
        if(!(g.compressed_size&0x8000))std::memset(output+pixel,shade,count);
        else for(size_t j=0;j<count;++j) {
            const size_t position=pixel+j;
            const size_t x=position/ch.h,y=ch.h-1-position%ch.h;
            output[y*ch.w+x]=shade;
        }
        pixel+=count;
    }
    return pixel==area;
}

struct point { float x,y; };
point midpoint(point a,point b) { return {(a.x+b.x)*.5f,(a.y+b.y)*.5f}; }
struct edge { float start,end,x,slope;int winding; };
struct contour_builder {
    std::vector<edge> edges;
    void line(point a,point b) {
        if(a.y==b.y)return;
        const int winding=a.y<b.y?1:-1;
        if(a.y>b.y)std::swap(a,b);
        edges.push_back({a.y,b.y,a.x,(b.x-a.x)/(b.y-a.y),winding});
    }
    void quadratic(point a,point control,point b,int depth=0) {
        const float dx=a.x-2*control.x+b.x,dy=a.y-2*control.y+b.y;
        // The quadratic's maximum deviation from its parameterized chord is
        // |a-2c+b|/4. Subdivide to at most 1/32 pixel at the requested size.
        if(dx*dx+dy*dy<=.015625f || depth==16){line(a,b);return;}
        const point ac=midpoint(a,control),cb=midpoint(control,b),m=midpoint(ac,cb);
        quadratic(a,ac,m,depth+1);quadratic(m,cb,b,depth+1);
    }
};
bool vector_glyph(const font &f,int code,const character &ch,uint8_t *output)
{
    const size_t offset=outline_offsets[code-FONT_MIN];
    if(offset==65535 || offset+8>sizeof(outline_data))return false;
    const uint8_t *p=outline_data+offset;
    const int xmin=int16_t(u16(p)),ymin=int16_t(u16(p+2));
    const size_t count=u16(p+4),contours=u16(p+6);
    const size_t flags_size=(count+7)/8,required=8+count*3+flags_size+contours*2;
    if(required>sizeof(outline_data)-offset)return false;
    if(!count)return contours==0;
    if(!contours)return false;
    const uint8_t *coordinates=p+8,*flags=coordinates+count*3,*ends=flags+flags_size;
    const float scale=float(f.h)/outline_units_per_em;
    auto position=[&](size_t index) {
        const uint8_t *v=coordinates+index*3;
        const uint32_t packed=uint32_t(v[0])|(uint32_t(v[1])<<8)|(uint32_t(v[2])<<16);
        return point{(xmin+int(packed>>12))*scale,f.baseline-(ymin+int(packed&4095))*scale};
    };
    auto on_curve=[&](size_t index){return bool(flags[index/8]&(1<<(index%8)));};
    contour_builder builder;
    builder.edges.reserve(count*2);
    size_t first=0;
    for(size_t contour=0;contour<contours;++contour) {
        const size_t last=u16(ends+2*contour);
        if(last<first || last>=count)return false;
        point start;size_t begin=first,end=last+1;
        if(on_curve(first)){start=position(first);++begin;}
        else if(on_curve(last)){start=position(last);end=last;}
        else start=midpoint(position(last),position(first));
        point current=start,control{};bool pending=false;
        for(size_t i=begin;i<end;++i) {
            const point next=position(i);
            if(on_curve(i)) {
                if(pending)builder.quadratic(current,control,next);
                else builder.line(current,next);
                current=next;pending=false;
            } else {
                if(pending) {
                    const point m=midpoint(control,next);
                    builder.quadratic(current,control,m);current=m;
                }
                control=next;pending=true;
            }
        }
        if(pending)builder.quadratic(current,control,start);
        else builder.line(current,start);
        first=last+1;
    }
    if(first!=count)return false;
    auto &edges=builder.edges;
    if(edges.empty())return true;
    std::sort(edges.begin(),edges.end(),[](const edge &a,const edge &b){return a.start<b.start;});

    // Nonzero-winding scan conversion of the COMPLETE glyph, including holes.
    // Sixteen vertical samples and analytic horizontal overlap provide AA.
    // Full spans update a difference array, not every pixel at every sample.
    // Scratch space is proportional to edges + row width, never a supersampled
    // full glyph bitmap. No shared/internal tessellation edges are shaded.
    constexpr int samples=16;
    struct active_edge { float end,x,step;int winding; };
    std::vector<active_edge> active;active.reserve(edges.size());
    std::vector<float> partial(ch.w),difference(size_t(ch.w)+1);
    const int first_y=std::max(0,int(floorf(edges.front().start)));
    float bottom=edges.front().end;
    for(const auto &e:edges)bottom=std::max(bottom,e.end);
    const int last_y=std::min(int(ch.h),int(ceilf(bottom)));
    size_t next=0;
    for(int y=first_y;y<last_y;++y) {
        std::fill(partial.begin(),partial.end(),0.f);
        std::fill(difference.begin(),difference.end(),0.f);
        auto span=[&](float left,float right) {
            left=std::max(0.f,left);right=std::min(float(ch.w),right);
            if(right<=left)return;
            const int a=int(left),b=int(right);
            if(a==b){if(a<ch.w)partial[a]+=right-left;return;}
            partial[a]+=a+1-left;
            if(b<ch.w)partial[b]+=right-b;
            if(a+1<b){difference[a+1]+=1;difference[b]-=1;}
        };
        for(int sub=0;sub<samples;++sub) {
            const float sy=y+(sub+.5f)/samples;
            active.erase(std::remove_if(active.begin(),active.end(),[&](const active_edge &e){return e.end<=sy;}),active.end());
            while(next<edges.size() && edges[next].start<=sy) {
                const auto &e=edges[next++];
                if(e.end>sy)active.push_back({e.end,e.x+(sy-e.start)*e.slope,e.slope/samples,e.winding});
            }
            std::sort(active.begin(),active.end(),[](const active_edge &a,const active_edge &b){return a.x<b.x;});
            int winding=0;float left=0;
            for(auto &e:active) {
                const int before=winding;winding+=e.winding;
                if(!before && winding)left=e.x;
                else if(before && !winding)span(left,e.x);
                e.x+=e.step;
            }
        }
        float full=0;
        for(int x=0;x<ch.w;++x) {
            full+=difference[x];
            // Quantize like an 8-bit coverage bitmap followed by alpha >> 5.
            const float coverage=std::max(0.f,full+partial[x]);
            output[size_t(y)*ch.w+x]=uint8_t(std::min(7,int(coverage*(255.f/(samples*32))+.015625f)));
        }
    }
    return true;
}
}

bool font_uses_raster(int index) { return index>=0 && index<FONT_COUNT && fonts[index].raster; }
size_t font_storage_bytes()
{
    size_t result=sizeof(outline_data)+sizeof(outline_offsets)+sizeof(raster_data)+sizeof(fonts);
    for(const auto &f:fonts) {
        result+=(FONT_MAX-FONT_MIN+1)*sizeof(character);
        if(f.raster)result+=(FONT_MAX-FONT_MIN+1)*sizeof(raster_glyph);
    }
    return result;
}
bool font_render_glyph(int index,unsigned char code,uint8_t *output,size_t capacity)
{
    if(index<0 || index>=FONT_COUNT || code<FONT_MIN || code>FONT_MAX)return false;
    const auto &f=fonts[index];const auto &ch=f.font_data[code-FONT_MIN];
    const size_t area=size_t(ch.w)*ch.h;
    if(!area || !output || capacity<area)return false;
    std::memset(output,0,area);
    const bool ok=f.raster?raster(f,code,ch,output):vector_glyph(f,code,ch,output);
    if(ok && ch.h<11)for(size_t i=0;i<area;++i)output[i]=output[i]>2?7:0;
    return ok;
}
