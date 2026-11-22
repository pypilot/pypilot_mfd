/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#include "text_benchmark.h"
#include <GL/freeglut.h>
#include <GL/glx.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>
#include "font_storage.h"

extern uint8_t *framebuffer;
static std::vector<uint8_t> guarded,expected;
static int rotation,font_size,frame_limit,frames;
static float angle=17,speed=5;
static bool paused;
static std::string sample="Wind 12.3";
static GLuint textures[2];
static auto last_frame=std::chrono::steady_clock::now();
static void require(bool ok,const char *message) {if(!ok)throw std::runtime_error(message);}
static size_t bytes() {return hardware.width*hardware.height/(hardware_is_rgb()?1:4);}
static void guards() {for(int i=0;i<16;++i)require(guarded[i]==0xa5&&guarded[guarded.size()-1-i]==0xa5,"Framebuffer guard overwritten");}
struct mask {int w,h;std::vector<uint8_t> data;};
static mask source_mask(int requested,const std::string &text) {
    require(draw_set_font(requested,text),"Font unavailable");
    int index=0;while(index<FONT_COUNT&&fonts[index].h!=requested)++index;
    require(index<FONT_COUNT,"Font metadata mismatch");
    mask out{draw_text_width(text),draw_text_height(text),{}};out.data.assign(out.w*out.h,0);
    int x=0;
    for(unsigned char c:text) {
        if(c<FONT_MIN||c>FONT_MAX)continue;
        const auto &ch=fonts[index].font_data[c-FONT_MIN];
        if(ch.w && ch.h) {
            std::vector<uint8_t> glyph(ch.w*ch.h);
            require(font_render_glyph(index,c,glyph.data(),glyph.size()),"Font source failed");
            for(int y=0;y<ch.h;++y)
                std::copy_n(glyph.data()+y*ch.w,ch.w,out.data.data()+y*out.w+x);
        }
        x+=ch.w;
    }
    return out;
}
static int floor16(int x) {return x>=0?x/16:-((-x+15)/16);}
static void oracle(const mask &m,int qx,int qy,int rot) {
    std::fill(expected.begin(),expected.end(),0);
    const int bx=floor16(qx),by=floor16(qy),fx=qx-bx*16,fy=qy-by*16;
    auto at=[&](int x,int y){return x>=0&&x<m.w&&y>=0&&y<m.h?m.data[y*m.w+x]:0;};
    for(int j=0;j<m.h+(fy!=0);++j)for(int i=0;i<m.w+(fx!=0);++i) {
        const int g=((16-fx)*(16-fy)*at(i,j)+fx*(16-fy)*at(i-1,j)+(16-fx)*fy*at(i,j-1)+fx*fy*at(i-1,j-1)+128)/256;
        if(!g)continue;
        int x=bx+i,y=by+j,old_x=x;
        if(rot==1){x=hardware.width-1-y;y=old_x;}
        if(rot==2){x=hardware.width-1-x;y=hardware.height-1-y;}
        if(rot==3){x=y;y=hardware.height-1-old_x;}
        if(x<0||y<0||x>=hardware.width||y>=hardware.height)continue;
        const size_t p=size_t(y)*hardware.width+x;
        if(hardware_is_rgb())expected[p]=uint8_t((g<<5)|(g<<2)|(g>>1));
        else expected[p/4]|=uint8_t((g>>1)<<(2*(p%4)));
    }
}
static void compare(const mask &m,int qx,int qy,int rot,const std::string &text) {
    draw_setup(rot);draw_clear(true);draw_color(TEXT_COLOR);
    draw_text_fixed16(int16_t(qx),int16_t(qy),text);guards();oracle(m,qx,qy,rot);
    if(std::memcmp(framebuffer,expected.data(),bytes())) {
        std::cerr<<"Text mismatch rotation="<<rot<<" origin="<<qx<<','<<qy<<" text="<<text<<'\n';
        for(size_t i=0;i<bytes();++i)if(framebuffer[i]!=expected[i]){std::cerr<<"byte "<<i<<" got "<<unsigned(framebuffer[i])<<" expected "<<unsigned(expected[i])<<'\n';break;}
        throw std::runtime_error("Fractional text differs from whole-string bilinear oracle");
    }
    draw_clear(true);draw_text_fp(qx/16.f,qy/16.f,text);
    require(!std::memcmp(framebuffer,expected.data(),bytes()),"Float text wrapper differs from Q4 drawing");guards();
    draw_clear(true);draw_text_previous_fixed16(int16_t(qx),int16_t(qy),text);
    require(!std::memcmp(framebuffer,expected.data(),bytes()),"Previous fractional renderer differs from oracle");guards();
}
static void checks() {
    const std::string small="MWgj";
    auto m=source_mask(14,small);
    for(int rot=0;rot<4;++rot) {
        // A fractional draw must prepare a missing rotated cache itself.
        draw_setup((rot+1)%4);draw_setup(rot);
        compare(m,5*16+3,7*16+11,rot,small);
        for(int fy=0;fy<16;++fy)for(int fx=0;fx<16;++fx)
            compare(m,5*16+fx,7*16+fy,rot,small);
    }
    for(int desired:{8,24,42,82,134,340}) {
        const std::string text=desired<30?std::string("gjA W. ")+char(1)+char(255)+"!":"12.3";
        m=source_mask(desired,text);
        for(int rot=0;rot<4;++rot) {
            const int w=rot%2?hardware.height:hardware.width,h=rot%2?hardware.width:hardware.height;
            for(const auto &phase:std::array<std::array<int,2>,5>{{{1,0},{0,15},{8,8},{15,1},{4,11}}})
                for(const auto &origin:std::array<std::array<int,2>,4>{{{3,5},{-3,-5},{-m.w/2,-m.h/2},{w-12,h-8}}})
                    compare(m,origin[0]*16+phase[0],origin[1]*16+phase[1],rot,text);
            // Whole-pixel positioning must preserve ALL old framebuffer bytes,
            // even with colored backgrounds and the mono writer's OR masks.
            std::vector<uint8_t> background(bytes()),reference(bytes());
            for(size_t i=0;i<bytes();++i)background[i]=uint8_t(i*37+(i>>6));
            for(const auto &origin:std::array<std::array<int,2>,3>{{{3,7},{-3,-5},{w-10,h-10}}}) {
                draw_setup(rot);draw_clear(true);draw_color(GAUGE_DIAL_COLOR);
                std::memcpy(framebuffer,background.data(),bytes());draw_text(origin[0],origin[1],text);
                std::memcpy(reference.data(),framebuffer,bytes());
                std::memcpy(framebuffer,background.data(),bytes());draw_text_fixed16(origin[0]*16,origin[1]*16,text);
                require(!std::memcmp(framebuffer,reference.data(),bytes()),"Whole-pixel text changed original behavior");guards();
            }
        }
    }
    // Rounding on either side of zero, including exact half-Q4 steps.
    source_mask(14,small);
    for(int rot=0;rot<4;++rot) {
        draw_setup(rot);
        for(const auto &p:std::array<std::array<float,2>,4>{{{-.03125f,10.03125f},{10.03125f,-.03125f},{-.1f,-.4f},{20.4f,30.7f}}}) {
            draw_clear(true);draw_color(TEXT_COLOR);draw_text_fixed16(int16_t(lroundf(p[0]*16)),int16_t(lroundf(p[1]*16)),small);
            std::memcpy(expected.data(),framebuffer,bytes());draw_clear(true);draw_text_fp(p[0],p[1],small);
            require(!std::memcmp(framebuffer,expected.data(),bytes()),"Text wrapper rounding is wrong");
        }
    }
    draw_setup(0);draw_clear(true);std::memcpy(expected.data(),framebuffer,bytes());
    for(float value:{std::numeric_limits<float>::quiet_NaN(),std::numeric_limits<float>::infinity(),
            -std::numeric_limits<float>::infinity(),std::numeric_limits<float>::max(),2047.96875f,-2048.03125f}) {
        draw_text_fp(value,10,small);draw_text_fp(10,value,small);
        require(!std::memcmp(framebuffer,expected.data(),bytes()),"Invalid text origin wrote pixels");
    }
    draw_text_fixed16(INT16_MIN,INT16_MIN,small);draw_text_fixed16(INT16_MAX,INT16_MAX,small);
    draw_text_fixed16(1,1,"");require(!std::memcmp(framebuffer,expected.data(),bytes()),"Offscreen/empty text wrote pixels");guards();
    std::cout<<"PASS: all 256 phases, four rotations, cold cache, previous renderer, mixed glyph heights/boundaries, clipping, integer compatibility, wrappers and guards\n";
}
static std::vector<uint8_t> rgb() {
    std::vector<uint8_t> image(hardware.width*hardware.height*3);
    for(int i=0;i<hardware.width*hardware.height;++i) {
        if(hardware_is_rgb()) {
            const unsigned v=framebuffer[i];image[3*i]=(v>>5)*255/7;image[3*i+1]=((v>>2)&7)*255/7;image[3*i+2]=(v&3)*85;
        } else image[3*i]=image[3*i+1]=image[3*i+2]=((framebuffer[i/4]>>(2*(i%4)))&3)*85;
    }
    return image;
}
static void render(bool fractional) {graphics_text_preview(angle*3.14159265358979323846f/180,fractional,font_size,sample,rotation);}
static void paint() {
    glClear(GL_COLOR_BUFFER_BIT);glEnable(GL_TEXTURE_2D);
    for(int column=0;column<2;++column) {
        render(column);const auto pixels=rgb();glBindTexture(GL_TEXTURE_2D,textures[column]);
        glTexSubImage2D(GL_TEXTURE_2D,0,0,0,hardware.width,hardware.height,GL_RGB,GL_UNSIGNED_BYTE,pixels.data());
        glBegin(GL_QUADS);glTexCoord2f(0,1);glVertex2f(column,0);glTexCoord2f(1,1);glVertex2f(column+1,0);
        glTexCoord2f(1,0);glVertex2f(column+1,1);glTexCoord2f(0,0);glVertex2f(column,1);glEnd();
    }
    glDisable(GL_TEXTURE_2D);glutSwapBuffers();
    if(frame_limit && ++frames>=frame_limit)glutLeaveMainLoop();
}
static void reshape(int w,int h) {
    const double scale=std::min(double(w)/(2*hardware.width),double(h)/hardware.height);
    const int vw=int(2*hardware.width*scale),vh=int(hardware.height*scale);
    glViewport((w-vw)/2,(h-vh)/2,vw,vh);glMatrixMode(GL_PROJECTION);glLoadIdentity();glOrtho(0,2,0,1,-1,1);
    glMatrixMode(GL_MODELVIEW);glLoadIdentity();
}
static void title() {
    int actual=font_size;draw_set_font(actual,sample);
    char value[180];snprintf(value,sizeof value,"Moving text - font %d - %.1f deg/s%s - Space pause, arrows step/speed, +/- font",actual,speed,paused?" (paused)":"");
    glutSetWindowTitle(value);
}
static void key(unsigned char k,int,int) {
    if(k==27||k=='q')glutLeaveMainLoop();
    if(k==' ')paused=!paused;
    if(k=='+'||k=='=')font_size=std::min(340,font_size+4);
    if(k=='-')font_size=std::max(8,font_size-4);
    title();glutPostRedisplay();
}
static void special(int k,int,int) {
    if(k==GLUT_KEY_LEFT||k==GLUT_KEY_RIGHT){paused=true;angle+=k==GLUT_KEY_LEFT?-.1f:.1f;}
    if(k==GLUT_KEY_UP)speed=std::min(90.f,speed*2);
    if(k==GLUT_KEY_DOWN)speed=std::max(.1f,speed*.5f);
    title();glutPostRedisplay();
}
static void tick(int) {
    const auto now=std::chrono::steady_clock::now();
    if(!paused)angle=fmodf(angle+speed*std::chrono::duration<float>(now-last_frame).count(),360);
    last_frame=now;glutPostRedisplay();glutTimerFunc(33,tick,0);
}
static void disable_vsync() {
    Display *d=glXGetCurrentDisplay();const GLXDrawable window=glXGetCurrentDrawable();const auto context=glXGetCurrentContext();
    if(!d||!window||!context)return;
    int screen=DefaultScreen(d);glXQueryContext(d,context,GLX_SCREEN,&screen);
    const char *available=glXQueryExtensionsString(d,screen);if(!available)return;
    const std::string extensions=std::string(" ")+available+" ";
    if(extensions.find(" GLX_EXT_swap_control ")!=std::string::npos) {
        auto set=reinterpret_cast<PFNGLXSWAPINTERVALEXTPROC>(glXGetProcAddress(reinterpret_cast<const GLubyte*>("glXSwapIntervalEXT")));
        if(set){set(d,window,0);return;}
    }
    if(extensions.find(" GLX_MESA_swap_control ")!=std::string::npos) {
        auto set=reinterpret_cast<PFNGLXSWAPINTERVALMESAPROC>(glXGetProcAddress(reinterpret_cast<const GLubyte*>("glXSwapIntervalMESA")));if(set)set(0);
    }
}
int main(int argc,char **argv) {
    try {
        bool mono=false,benchmark=false,cache_benchmark=false,check_only=false,view=false,text_set=false,font_set=false;
        std::string csv,image;float scale=0;graphics_benchmark_options options;
        for(int i=1;i<argc;++i) {
            const std::string arg=argv[i];auto next=[&](){require(++i<argc,"Missing argument");return argv[i];};
            if(arg=="--mono")mono=true;else if(arg=="--rgb")mono=false;
            else if(arg=="--font"){font_size=std::stoi(next());font_set=true;require(font_size>=8&&font_size<=340,"Font must be 8..340");}
            else if(arg=="--text"){sample=next();text_set=true;}
            else if(arg=="--benchmark")benchmark=true;
            else if(arg=="--cache-benchmark")benchmark=cache_benchmark=true;
            else if(arg=="--csv"){csv=next();benchmark=true;}
            else if(arg=="--check-only")check_only=true;else if(arg=="--view")view=true;
            else if(arg=="--image")image=next();
            else if(arg=="--rotation"){rotation=std::stoi(next());require(rotation>=0&&rotation<4,"Rotation must be 0..3");}
            else if(arg=="--frames"){frame_limit=std::stoi(next());require(frame_limit>0,"Frames must be positive");view=true;}
            else if(arg=="--angle"){angle=std::stof(next());require(std::isfinite(angle),"Invalid angle");}
            else if(arg=="--speed"){speed=std::stof(next());require(std::isfinite(speed)&&speed>=0&&speed<=90,"Speed must be 0..90");}
            else if(arg=="--scale"){scale=std::stof(next());require(std::isfinite(scale)&&scale>0&&scale<=6,"Scale must be 0..6");}
            else if(arg=="--ms"){options.batch_us=std::stod(next())*1000;require(std::isfinite(options.batch_us)&&options.batch_us>0&&options.batch_us<=1000000,"Use 0 < ms <= 1000");}
            else if(arg=="--iterations"){int n=std::stoi(next());require(n>0,"Iterations must be positive");options.iterations=n;}
            else if(arg=="--help") {
                std::cout<<"testtext [--rgb|--mono] [--font N] [--text TEXT] [--rotation 0..3]\n"
                    "  [--benchmark|--cache-benchmark] [--csv FILE] [--ms 5] [--iterations N] [--check-only]\n"
                    "  [--view] [--image FILE.ppm] [--angle DEG] [--speed DEG/SEC] [--scale N] [--frames N]\n"
                    "Default: integer vs cached fractional text orbiting slowly. Benchmark defaults to 12.3 at several fitting sizes; --font selects one.\n";return 0;
            } else throw std::runtime_error("Unknown argument: "+arg);
        }
        hardware=hardware_defaults((mono?2:8)*1024*1024);draw_setup(0);
        free(framebuffer);guarded.assign(bytes()+32,0xa5);framebuffer=guarded.data()+16;expected.resize(bytes());
        std::cout<<(mono?"Mono":"RGB332")<<' '<<hardware.width<<'x'<<hardware.height<<'\n';checks();
        if(!font_size)font_size=mono?18:42;
        if(benchmark) {
            std::cout<<graphics_benchmark_clock_name()<<"; -Os by default; "
                <<(cache_benchmark?"cold construction and warm drawing":"warm caches/workspace")
                <<"; no clear or display transfer. Text: "<<(text_set?sample:"12.3")<<'\n';
            FILE *out=csv.empty()?stdout:fopen(csv.c_str(),"w");require(out,"Cannot open CSV");
            if(cache_benchmark)graphics_text_cache_benchmark(out,options,rotation,text_set?sample:"12.3",font_set?font_size:0);
            else graphics_text_benchmark(out,options,rotation,text_set?sample:"12.3",font_set?font_size:0);
            if(out!=stdout){require(!fclose(out),"Cannot finish CSV");std::cout<<"CSV: "<<csv<<'\n';}
        }
        if(!image.empty()) {
            std::vector<uint8_t> atlas(2*hardware.width*hardware.height*3);
            for(int col=0;col<2;++col){render(col);auto pixels=rgb();for(int y=0;y<hardware.height;++y)
                std::memcpy(atlas.data()+(y*2*hardware.width+col*hardware.width)*3,pixels.data()+y*hardware.width*3,hardware.width*3);}
            std::ofstream out(image,std::ios::binary);out<<"P6\n"<<2*hardware.width<<' '<<hardware.height<<"\n255\n";
            out.write(reinterpret_cast<const char*>(atlas.data()),atlas.size());require(bool(out),"Cannot save image");
        }
        if(view||(!benchmark&&!check_only&&image.empty())) {
            int n=1;char *args[]={argv[0],nullptr};glutInit(&n,args);
            glutSetOption(GLUT_ACTION_ON_WINDOW_CLOSE,GLUT_ACTION_CONTINUE_EXECUTION);glutInitDisplayMode(GLUT_DOUBLE|GLUT_RGB);
            if(!scale)scale=mono?2:0.9f;
            glutInitWindowSize(int(2*hardware.width*scale),int(hardware.height*scale));glutCreateWindow("Moving text");disable_vsync();
            glGenTextures(2,textures);glPixelStorei(GL_UNPACK_ALIGNMENT,1);
            for(auto texture:textures){glBindTexture(GL_TEXTURE_2D,texture);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
                glTexImage2D(GL_TEXTURE_2D,0,GL_RGB8,hardware.width,hardware.height,0,GL_RGB,GL_UNSIGNED_BYTE,nullptr);}
            glutDisplayFunc(paint);glutReshapeFunc(reshape);glutKeyboardFunc(key);glutSpecialFunc(special);title();
            last_frame=std::chrono::steady_clock::now();glutTimerFunc(33,tick,0);glutMainLoop();
        }
        return 0;
    } catch(const std::exception &e){std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}
}
