/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#pragma once
#include "color_scheme_data.h"
#include <cstring>
#include <cstdlib>
#include <array>
#include <string>
#include <vector>

inline const char *canonical_color_scheme(const char *name) {
    if(!name || !std::strcmp(name,"none"))return "dark";
    if(!std::strcmp(name,"light"))return "day";
    return name;
}
inline size_t color_scheme_index(const char *name) {
    name=canonical_color_scheme(name);
    for(size_t i=0;i<COLOR_SCHEME_COUNT;++i)if(!std::strcmp(name,color_scheme_names[i]))return i;
    return 0;
}
constexpr uint8_t color_rgb332(uint32_t rgb) {
    return ((((rgb>>16)&255)*7+127)/255)<<5 |
           ((((rgb>>8)&255)*7+127)/255)<<2 | ((rgb&255)*3+127)/255;
}
constexpr uint8_t color_rgb222_to_rgb332(uint8_t c) {
    const unsigned r=(c>>4)&3,g=(c>>2)&3;
    return (((r<<1)|(r>>1))<<5)|(((g<<1)|(g>>1))<<2)|(c&3);
}
constexpr uint32_t color_rgb222_to_rgb888(uint8_t c) {
    return (((c>>4)&3)*85<<16)|(((c>>2)&3)*85<<8)|((c&3)*85);
}
// Channel lookup tables implement source-over coverage without multiplications,
// divisions, mode tests or a second framebuffer pass in the pixel loop.
struct color_coverage_tables {
    uint8_t rg[8*8*8]{},b[8*4*4]{};
    constexpr color_coverage_tables() {
        for(unsigned a=0;a<8;++a) {
            for(unsigned s=0;s<8;++s)for(unsigned d=0;d<8;++d)
                rg[(a<<6)|(s<<3)|d]=(s*a+d*(7-a)+3)/7;
            for(unsigned s=0;s<4;++s)for(unsigned d=0;d<4;++d)
                b[(a<<4)|(s<<2)|d]=(s*a+d*(7-a)+3)/7;
        }
    }
};
inline constexpr color_coverage_tables color_coverage;
inline uint8_t color_blend332(uint8_t source,uint8_t destination,uint8_t coverage) {
    return color_coverage.rg[(coverage<<6)|((source&0xe0)>>2)|(destination>>5)]<<5 |
           color_coverage.rg[(coverage<<6)|((source&0x1c)<<1)|((destination>>2)&7)]<<2 |
           color_coverage.b[(coverage<<4)|((source&3)<<2)|(destination&3)];
}

inline int color_lightness(uint32_t c) {
    return ((c>>16)&255)*299+((c>>8)&255)*587+(c&255)*114;
}
inline uint32_t color_mix888(uint32_t a,uint32_t b,unsigned shade) {
    uint32_t result=0;
    for(int shift:{0,8,16})result|=((((a>>shift)&255)*shade+((b>>shift)&255)*(7-shade)+3)/7)<<shift;
    return result;
}
// Resolve once on a scheme change. Derived styles do not add user settings or
// any work to the glyph, pixel or opaque scanline loops.
inline void color_resolve_rgb888(const uint8_t *base,uint32_t *out) {
    for(size_t i=0;i<COLOR_COUNT;++i) {
        const auto &r=color_roles[i];
        if(r.operation==color_operation::base){out[i]=color_rgb222_to_rgb888(base[r.a]);continue;}
        const auto a=out[r.a],b=out[r.b];
        switch(r.operation) {
        case color_operation::mix:out[i]=color_mix888(a,b,r.shade);break;
        case color_operation::contrast:
            out[i]=std::abs(color_lightness(out[TEXT_COLOR])-color_lightness(a))>=
                   std::abs(color_lightness(out[DISPLAY_BACKGROUND_COLOR])-color_lightness(a))?
                   out[TEXT_COLOR]:out[DISPLAY_BACKGROUND_COLOR];break;
        case color_operation::lighter:out[i]=color_lightness(a)>=color_lightness(b)?a:b;break;
        case color_operation::darker:out[i]=color_lightness(a)<=color_lightness(b)?a:b;break;
        default:out[i]=a;break;
        }
    }
}
inline void color_resolve_rgb332(const uint8_t *base,uint8_t *out) {
    uint32_t rgb[COLOR_COUNT];color_resolve_rgb888(base,rgb);
    for(size_t i=0;i<COLOR_COUNT;++i) {
        const auto &r=color_roles[i];
        switch(r.operation) {
        case color_operation::base:out[i]=color_rgb222_to_rgb332(base[r.a]);break;
        case color_operation::mix:out[i]=color_blend332(out[r.a],out[r.b],r.shade);break;
        case color_operation::contrast:out[i]=rgb[i]==rgb[TEXT_COLOR]?out[TEXT_COLOR]:out[DISPLAY_BACKGROUND_COLOR];break;
        case color_operation::lighter:case color_operation::darker:out[i]=rgb[i]==rgb[r.a]?out[r.a]:out[r.b];break;
        default:out[i]=out[r.a];break;
        }
    }
}

using color_base_values=std::array<uint8_t,COLOR_BASE_COUNT>;
void color_schemes_load();
uint32_t color_schemes_revision();
color_base_values color_scheme_colors(const std::string &name);
std::vector<std::string> color_schemes_names();
std::string color_schemes_json();
bool color_schemes_update(const std::string &message,std::string &error);
