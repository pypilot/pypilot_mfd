/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#pragma once
#include <algorithm>
#include <cstring>
#include <vector>

namespace draw_text_cached_detail {
// Each cursor walks the same cached, rotated RLE used by integer text. It
// consumes each visible source row once, reusing the preceding row below.
struct glyph {
    const uint8_t *data;
    int size,x,y,w,h;
    int offset=0,left=0,shade=0;
    int skip_left=0,copy=0,destination=0;
    __attribute__((always_inline)) int take(int wanted,int &value) {
        if(!left) {
            if(offset>=size){value=0;return wanted;}
            const int v=data[offset++];shade=v&(GRAYS-1);
            if(v&0x80) {
                if(offset>=size){value=0;return wanted;}
                left=(int(data[offset++])+1)*16+((v&0x78)>>3);
            } else left=(v>>3)+1;
        }
        const int n=std::min(wanted,left);left-=n;value=shade;return n;
    }
    void skip(int count) {int value;while(count)count-=take(count,value);}
};
// High-water workspaces, not additional glyph or fractional-phase caches.
static std::vector<glyph> glyphs;
struct run { uint16_t length,value; }; // horizontally filtered coverage * 16
static std::vector<run> rows;
struct row {
    run *runs;int count=0;
    __attribute__((always_inline)) void append(int length,int value) {
        if(!length)return;
        if(count && runs[count-1].value==value)runs[count-1].length+=length;
        else runs[count++]={uint16_t(length),uint16_t(value)};
    }
};
static const rglyph_t *cached_glyph(char c,const character &ch,int w,int h) {
    const auto key=std::make_pair(cur_font,c);
    const auto found=r_glyphs.find(key);
    if(found!=r_glyphs.end())return &found->second;
    if(!prepare_glyph(key,ch,w,h))return nullptr;
    return &r_glyphs.at(key);
}
static void read_row(row &out,int first_x,int last_x,int fx,int y) {
    out.count=0;
    int x=first_x-(fx!=0),left=0;
    auto feed=[&](int count,int shade) __attribute__((always_inline)) {
        // Seed the horizontal filter with the source pixel just left of the
        // visible output; it contributes to the first visible pixel only.
        if(x<first_x && count){left=shade;++x;--count;}
        if(!count)return;
        if(fx){out.append(1,(16-fx)*shade+fx*left);out.append(count-1,16*shade);}
        else out.append(count,16*shade);
        x+=count;left=shade;
    };
    for(auto &g:glyphs) {
        if(y<g.y || y>=g.y+g.h)continue;
        g.skip(g.skip_left);
        int remaining=g.copy;
        if(remaining) {
            feed(g.destination-x,0);
            while(remaining) {
                int value;const int n=g.take(remaining,value);remaining-=n;
                feed(n,value);
            }
        }
        g.skip(g.w-g.skip_left-g.copy);
    }
    feed(last_x+1-x,0);
}
}

template<bool RGB>
void renderer<RGB>::draw_text_fixed16(int16_t x,int16_t y,const std::string &str)
{
    if(x%16==0 && y%16==0){draw_text(x/16,y/16,str);return;}
    using namespace draw_text_cached_detail;
    using draw_fixed_detail::floor_div;
    const bool quarter=rotation==1 || rotation==3;
    const int logical_width=quarter?height:width,logical_height=quarter?width:height;
    int logical_x=int(floor_div<int32_t>(x,16));
    if(str.empty() || logical_x>=logical_width || floor_div<int32_t>(y,16)>=logical_height)return;

    // Rotate the fractional ORIGIN too, before taking its floor. Negative
    // fractional shifts at rotations 1/2/3 must carry into the preceding pixel.
    draw_fixed_detail::point<int32_t> origin={x,y};
    draw_fixed_detail::rotate(origin,width,height);
    const int bx=int(floor_div<int32_t>(origin.x,16)),by=int(floor_div<int32_t>(origin.y,16));
    const int fx=int(origin.x-bx*16),fy=int(origin.y-by*16);
    int advance=0,min_x=width,max_x=-1,min_y=height,max_y=-1;
    glyphs.clear();
    for(unsigned char c:str) {
        if(c<FONT_MIN || c>FONT_MAX)continue;
        const auto &ch=fonts[cur_font].font_data[c-FONT_MIN];
        if(logical_x>=logical_width)break;
        if(ch.w && ch.h && logical_x+ch.w>=0) {
            const int w=quarter?ch.h:ch.w,h=quarter?ch.w:ch.h;
            int gx=bx,gy=by;
            switch(rotation) {
            case 1:gx-=w-1;gy+=advance;break;
            case 2:gx-=advance+w-1;gy-=h-1;break;
            case 3:gy-=advance+h-1;break;
            default:gx+=advance;break;
            }
            if(gx<width && gy<height && gx+w+(fx!=0)>0 && gy+h+(fy!=0)>0) {
                if(const auto *cached=cached_glyph(char(c),ch,w,h)) {
                    glyphs.push_back({cached->data,cached->sz,gx,gy,w,h});
                    min_x=std::min(min_x,gx);max_x=std::max(max_x,gx+w-1);
                    min_y=std::min(min_y,gy);max_y=std::max(max_y,gy+h-1);
                }
            }
        }
        advance+=ch.w;logical_x+=ch.w;
    }
    if(glyphs.empty())return;
    // Rotations 2/3 walk the string toward decreasing physical coordinates.
    // Reading rows requires left-to-right glyph order (vertical order is also
    // convenient, though only one quarter-turned glyph occupies each row).
    if(rotation>=2)std::reverse(glyphs.begin(),glyphs.end());
    const int first_x=std::max(0,min_x),last_x=std::min(width-1,max_x+(fx!=0));
    const int first_y=std::max(0,min_y),last_y=std::min(height-1,max_y+(fy!=0));
    if(first_x>last_x || first_y>last_y)return;
    const int source_x=first_x-(fx!=0),source_end=last_x+1;
    const int stride=last_x-first_x+1;
    const int source_y=first_y-(fy!=0);
    rows.resize(size_t(stride)*2);
    row previous{rows.data()},current{rows.data()+stride};
    for(auto &g:glyphs) {
        g.skip(g.w*std::clamp(source_y-g.y,0,g.h));
        g.skip_left=std::clamp(source_x-g.x,0,g.w);
        const int left=std::max(source_x,g.x),right=std::min(source_end,g.x+g.w);
        g.copy=std::max(0,right-left);g.destination=left;
    }
    if(fy)read_row(previous,first_x,last_x,fx,first_y-1);
    else previous.append(stride,0);
    for(int py=first_y;py<=last_y;++py) {
        read_row(current,first_x,last_x,fx,py);
        int a=0,b=0,na=current.runs[0].length,nb=previous.runs[0].length,px=first_x;
        int pending=0,pending_x=first_x,pending_g=-1;
        while(px<=last_x) {
            const int n=std::min(na,nb);
            const int g=((16-fy)*current.runs[a].value+fy*previous.runs[b].value+128)>>8;
            if(g!=pending_g) {
                if(pending && pending_g>=(RGB?1:2))draw_scanline(pending_x,py,palette[color][pending_g],pending);
                pending_x=px;pending=0;pending_g=g;
            }
            pending+=n;px+=n;na-=n;nb-=n;
            if(px<=last_x) {
                if(!na)na=current.runs[++a].length;
                if(!nb)nb=previous.runs[++b].length;
            }
        }
        if(pending && pending_g>=(RGB?1:2))draw_scanline(pending_x,py,palette[color][pending_g],pending);
        std::swap(previous,current);
    }
}
void draw_text_fixed16(int16_t x,int16_t y,const std::string &str)
{
    if(hardware_is_rgb())renderer<true>::draw_text_fixed16(x,y,str);
    else renderer<false>::draw_text_fixed16(x,y,str);
}
void draw_text_fp(float x,float y,const std::string &str)
{
    x=roundf(x*DRAW_FIXED_SCALE);y=roundf(y*DRAW_FIXED_SCALE);
    if(!(x>=INT16_MIN && x<=INT16_MAX && y>=INT16_MIN && y<=INT16_MAX))return;
    draw_text_fixed16(int16_t(x),int16_t(y),str);
}

#ifdef MFD_THICK_LINE_BENCHMARK
#include "draw_text_previous.h"
#endif
