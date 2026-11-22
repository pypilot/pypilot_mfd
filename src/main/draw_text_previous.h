/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#pragma once
#include <algorithm>
#include <cstdlib>
#include <cstring>

// Benchmark-only baseline: the previous unrotated-RLE fractional renderer.
// Keep its work/row filtering unchanged when comparing with the cached path.
namespace draw_text_previous_detail {
// The historical row-filtering algorithm still consumes unrotated RLE. Its
// benchmark-only source cache now comes from the selected raster/vector font
// loader, so all three drawing paths use the same glyph coverage.
struct source_glyph { int w,h,size;std::vector<uint8_t> data; };
static std::map<std::pair<int,unsigned char>,source_glyph> sources;
static const source_glyph &source_for(int index,unsigned char code) {
    const auto key=std::make_pair(index,code);
    auto found=sources.find(key);
    if(found!=sources.end())return found->second;
    const auto &ch=fonts[index].font_data[code-FONT_MIN];
    source_glyph g{ch.w,ch.h,0,{}};
    const int area=ch.w*ch.h;
    if(area) {
        std::vector<uint8_t> pixels(area);
        if(font_render_glyph(index,code,pixels.data(),pixels.size())) {
            g.data.resize(area);g.size=encode_glyph_rle(pixels.data(),area,g.data.data());g.data.resize(g.size);
        }
    }
    return sources.emplace(key,std::move(g)).first->second;
}
struct run { uint16_t length,value; }; // value is horizontal coverage * 16
struct workspace {
    void *data=nullptr;size_t capacity=0;
    ~workspace(){free(data);}
    bool reserve(size_t size) {
        if(size<=capacity)return true;
        void *next=malloc(size);
        if(!next)return false;
        free(data);data=next;capacity=size;return true;
    }
};
static workspace scratch;
struct cursor {
    const source_glyph &glyph;
    int offset=0,left=0;
    uint8_t shade=0;
    explicit cursor(const source_glyph &g):glyph(g){}
    __attribute__((always_inline)) int take(int wanted,uint8_t &g) {
        if(!left) {
            if(offset>=glyph.size){g=0;return wanted;}
            const uint8_t v=glyph.data[offset++];shade=v&(GRAYS-1);
            if(glyph.h<11)shade=shade>2?GRAYS-1:0; // preserve small-font policy
            if(v&0x80) {
                if(offset>=glyph.size){g=0;return wanted;}
                left=(int(glyph.data[offset++])+1)*16+((v&0x78)>>3);
            } else left=(v>>3)+1;
        }
        const int n=std::min(left,wanted);left-=n;g=shade;return n;
    }
    void skip(int count) {uint8_t g;while(count)count-=take(count,g);}
};
struct row {
    run *runs;int count=0;
    __attribute__((always_inline)) void append(int length,int value) {
        if(!length)return;
        if(count && runs[count-1].value==value)runs[count-1].length+=length;
        else runs[count++]={uint16_t(length),uint16_t(value)};
    }
};
// Build a horizontally filtered row in runs: only the first pixel of a source
// run needs interpolation, and the rest retains its original constant shade.
// 'left' is the previous glyph's last source pixel, NOT a rounded output pixel.
inline uint8_t horizontal(cursor &source,row &out,int width,int fx,uint8_t left,bool blank) {
    out.count=0;
    if(blank) {
        if(fx){out.append(1,fx*left);out.append(width-1,0);}
        else out.append(width,0);
        return 0;
    }
    for(int remaining=width;remaining;) {
        uint8_t g;const int n=source.take(remaining,g);remaining-=n;
        if(fx) {out.append(1,(16-fx)*g+fx*left);out.append(n-1,16*g);}
        else out.append(n,16*g);
        left=g;
    }
    return left;
}
}

template<bool RGB> template<int Rotation>
void renderer<RGB>::draw_text_fractional_previous(int x,int y,int fx,int fy,const std::string &str)
{
    using namespace draw_text_previous_detail;
    constexpr int logical_width=Rotation%2?height:width,logical_height=Rotation%2?width:height;
    if(str.empty() || x>=logical_width || y>=logical_height)return;
    int max_width=0,max_height=0,measure_x=x;
    for(unsigned char c:str) {
        if(c<FONT_MIN || c>FONT_MAX)continue;
        const character &ch=fonts[cur_font].font_data[c-FONT_MIN];
        if(measure_x+ch.w>=0) {
            max_width=std::max(max_width,int(ch.w));max_height=std::max(max_height,int(ch.h));
        }
        measure_x+=ch.w;if(measure_x>=logical_width)break;
    }
    if(!max_width || !max_height || y+max_height+(fy!=0)<=0)return;
    // The current font set needs under 2 KiB, even at its largest size. Only
    // grow this shared high-water workspace, never allocate once per phase/frame.
    if(max_width>UINT16_MAX)return;
    const size_t row_capacity=size_t(max_width)+1;
    if(!scratch.reserve(2*row_capacity*sizeof(run)+size_t(max_height)+1))return;
    run *current=static_cast<run*>(scratch.data),*previous=current+row_capacity;
    auto *carry=reinterpret_cast<uint8_t*>(previous+row_capacity);
    std::memset(carry,0,size_t(max_height)+1);
    const int first=std::max(0,-y-1); // one preceding source row for vertical filtering
    const int limit=std::min(max_height+(fy!=0),logical_height-y);

    auto emit=[&](int px,int py,int count,uint8_t g) {
        if(g<(RGB?1:2) || py<0 || py>=logical_height)return;
        const int first_x=std::max(0,px),last_x=std::min(logical_width,px+count);
        if(first_x>=last_x)return;
        const uint8_t value=palette[color][g];
        if constexpr (Rotation==0)draw_scanline(first_x,py,value,last_x-first_x);
        else if constexpr (Rotation==2)draw_scanline(width-last_x,height-1-py,value,last_x-first_x);
        else if constexpr (Rotation==1) {
            for(int i=first_x;i<last_x;++i)draw_scanline(width-1-py,i,value,1);
        } else {
            for(int i=first_x;i<last_x;++i)draw_scanline(py,height-1-i,value,1);
        }
    };
    int carry_height=0;
    for(unsigned char c:str) {
        if(c<FONT_MIN || c>FONT_MAX)continue;
        const source_glyph &ch=source_for(cur_font,c);
        const int w=ch.w;
        if(!w)continue;
        if(x>=logical_width)return;
        if(x+w<0){x+=w;continue;}
        cursor source(ch);
        source.skip(w*std::min(first,ch.h));
        row prev{previous,1};previous[0]={uint16_t(w),0};
        row cur{current};
        const int end=std::min(limit,std::max(ch.h,carry_height)+(fy!=0));
        for(int j=first;j<end;++j) {
            // Defer the right spill to the NEXT glyph's first column, so
            // adjacent glyphs contribute to that pixel before quantization.
            const uint8_t old=carry[j];
            carry[j]=horizontal(source,cur,w,fx,old,j>=ch.h || !ch.size);
            int a=0,b=0,na=cur.runs[0].length,nb=prev.runs[0].length,px=0;
            int pending=0,pending_x=0,pending_g=-1;
            while(px<w) {
                const int n=std::min(na,nb);
                const int g=((16-fy)*cur.runs[a].value+fy*prev.runs[b].value+128)>>8;
                if(g!=pending_g) {
                    if(pending)emit(x+pending_x,y+j,pending,uint8_t(pending_g));
                    pending_x=px;pending=0;pending_g=g;
                }
                pending+=n;px+=n;na-=n;nb-=n;
                if(px<w) {
                    if(!na)na=cur.runs[++a].length;
                    if(!nb)nb=prev.runs[++b].length;
                }
            }
            if(pending)emit(x+pending_x,y+j,pending,uint8_t(pending_g));
            std::swap(prev,cur);
        }
        // The row buffers can swap an odd number of times for a glyph.
        previous=prev.runs;current=cur.runs;
        carry_height=ch.h;x+=w;
    }
    if(fx && x<logical_width) {
        int old=0;
        for(int j=first;j<std::min(limit,carry_height+(fy!=0));++j) {
            const int g=(fx*((16-fy)*carry[j]+fy*old)+128)>>8;
            emit(x,y+j,1,uint8_t(g));old=carry[j];
        }
    }
}

template<bool RGB>
void renderer<RGB>::draw_text_previous_fixed16(int16_t x,int16_t y,const std::string &str)
{
    if(x%16==0 && y%16==0){draw_text(x/16,y/16,str);return;}
    const int bx=int(draw_fixed_detail::floor_div<int32_t>(x,16));
    const int by=int(draw_fixed_detail::floor_div<int32_t>(y,16));
    const int fx=x-bx*16,fy=y-by*16;
    switch(rotation) {
    case 1:draw_text_fractional_previous<1>(bx,by,fx,fy,str);break;
    case 2:draw_text_fractional_previous<2>(bx,by,fx,fy,str);break;
    case 3:draw_text_fractional_previous<3>(bx,by,fx,fy,str);break;
    default:draw_text_fractional_previous<0>(bx,by,fx,fy,str);break;
    }
}
void draw_text_previous_fixed16(int16_t x,int16_t y,const std::string &str)
{
    if(hardware_is_rgb())renderer<true>::draw_text_previous_fixed16(x,y,str);
    else renderer<false>::draw_text_previous_fixed16(x,y,str);
}
