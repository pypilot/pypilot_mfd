/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#include "font_storage.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <vector>

static void require(bool value,const char *message){if(!value)throw std::runtime_error(message);}
static void u16(FILE *file,unsigned n){fputc(n&255,file);fputc(n>>8,file);}
int main(int argc,char **argv)
{
    try {
        FILE *file=nullptr;
        if(argc==3 && !strcmp(argv[1],"--dump"))file=fopen(argv[2],"wb");
        else require(argc==1,"Usage: testfonts [--dump file]");
        if(argc==3)require(file,"Cannot create glyph dump");
        if(file){fwrite("FNT1",1,4,file);u16(file,FONT_COUNT);u16(file,FONT_RASTER_MAX_SIZE);}
        size_t glyphs=0,gray=0;
        for(int index=0;index<FONT_COUNT;++index) {
            require(font_uses_raster(index)==(font_sizes[index]<=FONT_RASTER_MAX_SIZE),"Raster cutoff mismatch");
            require(fonts[index].h==font_sizes[index],"Font list changed");
            for(unsigned code=FONT_MIN;code<=FONT_MAX;++code) {
                const auto &ch=fonts[index].font_data[code-FONT_MIN];
                const size_t area=size_t(ch.w)*ch.h;
                if(!area)continue;
                std::vector<uint8_t> storage(area+32,0xa5);
                auto *pixels=storage.data()+16;
                require(!font_render_glyph(index,code,pixels,area-1),"Short output buffer was accepted");
                require(font_render_glyph(index,code,pixels,area),"Glyph render failed");
                for(int i=0;i<16;++i)require(storage[i]==0xa5 && storage[area+16+i]==0xa5,"Glyph buffer overrun");
                for(size_t i=0;i<area;++i) {
                    require(pixels[i]<=7,"Coverage exceeds 3 bits");
                    if(ch.h<11)require(pixels[i]==0 || pixels[i]==7,"Small glyph monochrome policy changed");
                    gray+=pixels[i]>0 && pixels[i]<7;
                    if(code==' ')require(!pixels[i],"Space contains ink");
                }
                if(file){u16(file,font_sizes[index]);u16(file,code);u16(file,ch.w);u16(file,ch.h);fwrite(pixels,1,area,file);}
                ++glyphs;
            }
        }
        uint8_t guard=123;
        require(!font_render_glyph(-1,'A',&guard,1) && !font_render_glyph(FONT_COUNT,'A',&guard,1),"Invalid font index accepted");
        require(!font_render_glyph(0,0,&guard,1) && !font_render_glyph(0,255,&guard,1),"Invalid character accepted");
        require(guard==123,"Invalid request wrote pixels");
        require(gray>0,"Vector glyphs have no antialiasing");
        if(file)require(!fclose(file),"Cannot finish dump");
        printf("PASS: %zu glyphs across %d sizes, cutoff %d, %zu font bytes, bounds, coverage and monochrome policy\n",glyphs,FONT_COUNT,FONT_RASTER_MAX_SIZE,font_storage_bytes());
    } catch(const std::exception &e){fprintf(stderr,"FAIL: %s\n",e.what());return 1;}
}
