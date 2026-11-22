/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#include "graphics_benchmark.h"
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

extern uint8_t *framebuffer;
static std::vector<uint8_t> guarded;
static float angle=17, speed=5;
static bool paused;
static int compare=-1;
static int frames, frame_limit;
static GLuint texture;
static auto last_frame=std::chrono::steady_clock::now();
static void require(bool ok,const char *message) {if (!ok) throw std::runtime_error(message);}
static size_t bytes() {return hardware.width*hardware.height/(hardware_is_rgb() ? 1 : 4);}
static std::vector<uint8_t> snapshot() {return {framebuffer,framebuffer+bytes()};}
static unsigned level(int x,int y) {
    const int i=y*hardware.width+x;
    return hardware_is_rgb() ? framebuffer[i]>>5 : (framebuffer[i/4]>>(2*(i%4)))&3;
}
static void clear() {draw_clear(true); draw_color(TEXT_COLOR);}
static void guards() {
    for (int i=0; i<16; ++i) require(guarded[i]==0xa5 && guarded[guarded.size()-1-i]==0xa5,"Framebuffer guard overwritten");
}
using Triangle=std::array<float,6>;
static void triangle(const Triangle &p) {draw_triangle_fp(p[0],p[1],p[2],p[3],p[4],p[5]);}
static unsigned quantize(float c) {
    unsigned v=unsigned(std::clamp(c,0.0f,1.0f)*7+.5f);
    return hardware_is_rgb() ? v : v>>1;
}
// Independent supersampling oracle: test sample points against all three edges.
static float reference_area(const Triangle &p,int x,int y) {
    unsigned count=0;
    for (int sy=0; sy<24; ++sy) for (int sx=0; sx<24; ++sx) {
        const double px=x-.5+(sx+.5)/24,py=y-.5+(sy+.5)/24;
        bool positive=false,negative=false;
        for (int i=0; i<3; ++i) {
            int j=(i+1)%3;
            const double d=(p[2*j]-p[2*i])*(py-p[2*i+1])-(p[2*j+1]-p[2*i+1])*(px-p[2*i]);
            positive|=d>0; negative|=d<0;
        }
        count+=!(positive && negative);
    }
    return count/576.0f;
}
static void checks() {
    const unsigned maximum=hardware_is_rgb()?7:3;
    for (int rot=0; rot<4; ++rot) {
        draw_setup(rot);
        Triangle t={10.2f,11.4f,37.3f,15.7f,17.6f,38.2f};
        clear(); triangle(t); const auto original=snapshot();
        std::array<int,3> order={0,1,2};
        do {
            Triangle p;
            for (int i=0; i<3; ++i) {p[2*i]=t[2*order[i]];p[2*i+1]=t[2*order[i]+1];}
            clear(); triangle(p); require(original==snapshot(),"Triangle winding/vertex order changed coverage");
        } while (std::next_permutation(order.begin(),order.end()));
        for (const auto &l:std::array<std::array<float,4>,6>{{
                {8.2f,20.3f,70.7f,20.3f},{20.4f,8.1f,20.4f,70.9f},
                {12.3f,14.7f,64.1f,55.3f},{14.3f,63.8f,62.7f,12.5f},
                {-15.1f,-5.3f,43.7f,50.2f},{20.2f,20.3f,20.25f,20.31f}}}) {
            clear(); draw_line_fp(l[0],l[1],l[2],l[3]);auto a=snapshot();
            clear(); draw_line_fp(l[2],l[3],l[0],l[1]);require(a==snapshot(),"Line endpoint reversal changed coverage");
            guards();
        }
        // Compare rotation against the same raster in physical coordinates.
        clear(); triangle(t); const auto rotated=snapshot();
        for (int i=0; i<3; ++i) {
            float x=t[2*i],y=t[2*i+1];
            if (rot==1) {t[2*i]=hardware.width-1-y;t[2*i+1]=x;}
            if (rot==2) {t[2*i]=hardware.width-1-x;t[2*i+1]=hardware.height-1-y;}
            if (rot==3) {t[2*i]=y;t[2*i+1]=hardware.height-1-x;}
        }
        draw_setup(0);clear();triangle(t);
        // Different canonical vertex after rotation can differ at quantization ties.
        const auto physical=snapshot();
        for (size_t i=0; i<physical.size(); ++i) {
            if (hardware_is_rgb()) require(std::abs(int(physical[i]>>5)-int(rotated[i]>>5))<=1,"Triangle rotation mismatch");
            else for (int j=0; j<4; ++j)
                require(std::abs(int((physical[i]>>(2*j))&3)-int((rotated[i]>>(2*j))&3))<=1,"Mono triangle rotation mismatch");
        }
    }
    draw_setup(0);
    for (const Triangle &t:std::array<Triangle,9>{{
            {6.2f,7.1f,31.8f,12.4f,16.3f,35.6f}, {8.0f,8.0f,32.0f,8.0f,8.0f,32.0f},
            {-6.2f,5.2f,32.4f,9.6f,15.6f,35.4f}, {8.1f,-4.3f,33.9f,12.6f,7.2f,36.7f},
            {9.1f,11.4f,9.2f,11.7f,9.5f,11.4f}, {5.2f,20.2f,35.8f,20.3f,18.6f,20.7f},
            {4.7f,4.7f,30.3f,30.3f,29.9f,30.5f},
            {8.5f,8.5f,32.5f,8.5f,8.5f,32.5f}, {-.5f,-.5f,34.5f,-.5f,-.5f,34.5f}}}) {
        clear();triangle(t);
        for (int y=0; y<40; ++y) for (int x=0; x<40; ++x)
            require(std::abs(int(level(x,y))-int(quantize(reference_area(t,x,y))))<=1,"Triangle disagrees with independent coverage oracle");
        guards();
    }
    clear();draw_line_fp(10,20,80,20);
    require(level(40,20)==maximum && !level(40,19) && !level(40,21),"Integer-position horizontal FP line width wrong");
    clear();draw_line_fp(10,20.25f,80,20.25f);
    require(level(40,20)==quantize(.75f) && level(40,21)==quantize(.25f),"Line lost fractional coverage");
    clear();draw_line_fp(10,20.1f,80,20.1f);
    auto a=snapshot();clear();draw_line_fp(10,20.4f,80,20.4f);
    require(a!=snapshot(),"Subpixel line movement did not change pixels");
    clear();triangle({10.1f,10.1f,50.1f,10.1f,10.1f,50.1f});a=snapshot();
    clear();triangle({10.4f,10.1f,50.4f,10.1f,10.4f,50.1f});
    require(a!=snapshot(),"Subpixel triangle movement did not change pixels");
    require(level(10,20)==quantize(.1f),"Vertical triangle edge fractional area wrong");
    clear();draw_line_fp(20,20,20,20);require(level(20,20)==maximum,"Zero-length line missing");
    clear();const auto no_area=snapshot();triangle({10,10,20,20,30,30});
    require(no_area==snapshot(),"Zero-area filled triangle drew an outline");
    clear();const auto empty=snapshot();
    const float nan=std::numeric_limits<float>::quiet_NaN(),inf=std::numeric_limits<float>::infinity();
    draw_line_fp(nan,0,30,30);draw_line_fp(0,0,inf,30);
    triangle({0,0,1,1,inf,0});triangle({0,0,nan,1,1,0});
    triangle({-30,-30,-20,-10,-10,-20});draw_line_fp(-50,-30,-40,-40);
    require(snapshot()==empty,"Invalid/offscreen shape modified framebuffer");guards();
    std::cout<<"PASS: fractional coverage, independent triangle oracle, permutations, reversals, rotations, clipping and guards\n";
}

static std::vector<uint8_t> fixed_triangle_picture(const std::array<int16_t,6> &p,bool fixed) {
    clear();
    if(fixed)draw_triangle_fixed16(p[0],p[1],p[2],p[3],p[4],p[5]);
    else draw_triangle_fp(p[0]/16.f,p[1]/16.f,p[2]/16.f,p[3]/16.f,p[4]/16.f,p[5]/16.f);
    guards();return snapshot();
}
static void fixed_checks() {
    auto compare_triangle=[&](const std::array<int16_t,6> &p) {
        const auto fixed=fixed_triangle_picture(p,true),reference=fixed_triangle_picture(p,false);
        require(fixed==reference,"Triangle float wrapper differs from direct Q4 drawing");
    };
    for(int rot=0;rot<4;++rot) {
        draw_setup(rot);
        const int w=rot%2?hardware.height:hardware.width,h=rot%2?hardware.width:hardware.height;
        for(float radius:{3.f,24.f,std::min(w,h)*.35f}) for(int a=0;a<16;++a) {
            subpixel_pose pose;graphics_subpixel_pose(pose,w*.5f+.25f,h*.5f+.25f,radius,.123f+a*.3926990817f);
            std::array<int16_t,6> p;std::copy(pose.q16,pose.q16+6,p.begin());compare_triangle(p);
            const auto *q=pose.line16;const auto *f=pose.line;
            clear();draw_line_fixed16(q[0],q[1],q[2],q[3]);const auto expected=snapshot();
            clear();draw_line_fp(f[0],f[1],f[2],f[3]);
            require(expected==snapshot(),"Float line wrapper differs from rounded Q4 drawing");
            clear();draw_line_fixed16(q[2],q[3],q[0],q[1]);
            require(expected==snapshot(),"Fixed line reversal changed pixels");guards();
        }
        for(const auto &p:std::array<std::array<int16_t,6>,8>{{
                {-32768,-32768,32767,-32768,0,32767}, {-32768,32767,32767,-32768,0,0},
                {136,136,520,136,136,520}, {-8,-8,552,-8,-8,552},
                {-160,161,800,162,160,169}, {257,-128,258,1000,263,600},
                {160,160,320,320,480,480}, {160,160,161,161,162,160}}}) {
            compare_triangle(p);auto expected=fixed_triangle_picture(p,true);
            auto reverse=p;std::swap(reverse[0],reverse[4]);std::swap(reverse[1],reverse[5]);
            require(expected==fixed_triangle_picture(reverse,true),"Fixed triangle winding changed pixels");
            clear();draw_line_fixed16(p[0],p[1],p[2],p[3]);expected=snapshot();
            clear();draw_line_fp(p[0]/16.f,p[1]/16.f,p[2]/16.f,p[3]/16.f);
            require(expected==snapshot(),"Float line wrapper lost the full signed-16 range");guards();
        }
    }
    draw_setup(0);
    std::cout<<"PASS: fixed triangles, float line wrapper matches Q4 pixels, full 16-bit range, rotations and reversals\n";
}
static void wrapper_checks() {
    struct test_case {float p[4];int16_t q[4];};
    const test_case cases[]={
        {{-.03125f,10.03125f,80.03125f,50.03125f},{-1,161,1281,801}},
        {{-10.03125f,-.03125f,40.03125f,80.03125f},{-161,-1,641,1281}},
        {{-2048.f,0,2047.9375f,100},{INT16_MIN,0,INT16_MAX,1600}},
        {{-2048.015625f,0,2047.953125f,100},{INT16_MIN,0,INT16_MAX,1600}}
    };
    struct triangle_case {float p[6];int16_t q[6];};
    const triangle_case triangles[]={
        {{-.03125f,10.03125f,80.03125f,50.03125f,12.03125f,-10.03125f},{-1,161,1281,801,193,-161}},
        {{-2048.f,0,2047.9375f,100,0,100},{INT16_MIN,0,INT16_MAX,1600,0,1600}},
        {{1,1,1.01f,1.01f,1.02f,1},{16,16,16,16,16,16}}
    };
    for(int rot=0;rot<4;++rot) {
        draw_setup(rot);
        for(const auto &c:cases) {
            clear();draw_line_fixed16(c.q[0],c.q[1],c.q[2],c.q[3]);const auto expected=snapshot();
            clear();draw_line_fp(c.p[0],c.p[1],c.p[2],c.p[3]);
            require(expected==snapshot(),"Float conversion rounding/tie/range behavior is wrong");guards();
        }
        for(const auto &c:triangles) {
            clear();draw_triangle_fixed16(c.q[0],c.q[1],c.q[2],c.q[3],c.q[4],c.q[5]);const auto expected=snapshot();
            clear();draw_triangle_fp(c.p[0],c.p[1],c.p[2],c.p[3],c.p[4],c.p[5]);
            require(expected==snapshot(),"Triangle wrapper rounding/rotation differs from Q4 drawing");guards();
            clear();draw_triangle_split_fixed16(c.q[0],c.q[1],c.q[2],c.q[3],c.q[4],c.q[5]);const auto split=snapshot();
            clear();draw_triangle_split_fp(c.p[0],c.p[1],c.p[2],c.p[3],c.p[4],c.p[5]);
            require(split==snapshot(),"Split triangle wrapper differs from Q4 drawing");guards();
        }
        clear();const auto empty=snapshot();
        const float bad[]={std::numeric_limits<float>::quiet_NaN(),std::numeric_limits<float>::infinity(),
            -std::numeric_limits<float>::infinity(),std::numeric_limits<float>::max(),
            -std::numeric_limits<float>::max(),2047.96875f,-2048.03125f};
        for(float value:bad) for(int coordinate=0;coordinate<4;++coordinate) {
            float p[]={10,10,80,60};p[coordinate]=value;
            draw_line_fp(p[0],p[1],p[2],p[3]);
            require(empty==snapshot(),"Invalid float coordinate drew pixels or wrapped");guards();
        }
        for(float value:bad)for(int coordinate=0;coordinate<6;++coordinate) {
            float p[]={10,10,80,10,10,80};p[coordinate]=value;
            draw_triangle_fp(p[0],p[1],p[2],p[3],p[4],p[5]);
            require(empty==snapshot(),"Invalid triangle float coordinate drew pixels or wrapped");guards();
            draw_triangle_split_fp(p[0],p[1],p[2],p[3],p[4],p[5]);
            require(empty==snapshot(),"Invalid split triangle coordinate drew pixels or wrapped");guards();
        }
    }
    draw_setup(0);
    std::cout<<"PASS: positive/negative half-step rounding, range boundaries, NaN/infinity and overflow rejection\n";
}

static void axis_line_checks() {
    auto logical=[](int x,int y,int rot) {
        const int old_x=x;
        if(rot==1){x=hardware.width-1-y;y=old_x;}
        if(rot==2){x=hardware.width-1-x;y=hardware.height-1-y;}
        if(rot==3){x=y;y=hardware.height-1-old_x;}
        return level(x,y);
    };
    for(int rot=0;rot<4;++rot) {
        draw_setup(rot);
        for(int f=0;f<16;++f) {
            clear();draw_line_fixed16(10*16+4,20*16+f,100*16+12,20*16+f);
            for(int x=30;x<=80;++x) {
                require(logical(x,20,rot)==quantize(1-f/16.f),"Horizontal fractional lower row coverage wrong");
                require(logical(x,21,rot)==quantize(f/16.f),"Horizontal fractional upper row coverage wrong");
                require(!logical(x,19,rot)&&!logical(x,22,rot),"Horizontal line spilled into a third row");
            }
            clear();draw_line_fixed16(40*16+f,10*16+4,40*16+f,100*16+12);
            for(int y=30;y<=80;++y) {
                require(logical(40,y,rot)==quantize(1-f/16.f),"Vertical fractional left column coverage wrong");
                require(logical(41,y,rot)==quantize(f/16.f),"Vertical fractional right column coverage wrong");
                require(!logical(39,y,rot)&&!logical(42,y,rot),"Vertical line spilled into a third column");
            }
            guards();
        }
    }
    draw_setup(0);
    // Independent distance-to-segment oracle for short strokes and tips. The
    // long-line checks exercise the fast loop; these deliberately have no body.
    for(int fx=0;fx<16;fx+=4)for(int fy=0;fy<16;fy+=4)
        for(const auto &d:std::array<std::array<int,2>,7>{{{0,0},{1,0},{0,1},{1,1},{-8,3},{16,-16},{33,9}}}) {
            const int ax=20*16+fx,ay=20*16+fy,bx=ax+d[0],by=ay+d[1];
            clear();draw_line_fixed16(ax,ay,bx,by);
            const double dx=(bx-ax)/16.,dy=(by-ay)/16.,length2=dx*dx+dy*dy;
            for(int y=17;y<25;++y)for(int x=17;x<25;++x) {
                const double px=x-ax/16.,py=y-ay/16.;
                const double t=length2?std::clamp((px*dx+py*dy)/length2,0.,1.):0.;
                const double distance=std::hypot(px-t*dx,py-t*dy);
                require(std::abs(int(level(x,y))-int(quantize(float(1-distance))))<=1,"Short-line endpoint coverage disagrees with distance oracle");
            }
            guards();
        }
    std::cout<<"PASS: all 16 horizontal/vertical phases in every rotation, zero-length and fractional endpoint coverage\n";
}

static std::vector<uint8_t> rgb() {
    std::vector<uint8_t> out(hardware.width*hardware.height*3);
    for (int y=0; y<hardware.height; ++y) for (int x=0; x<hardware.width; ++x) {
        const int i=y*hardware.width+x;
        if (hardware_is_rgb()) {
            unsigned v=framebuffer[i];out[3*i]=(v>>5)*255/7;out[3*i+1]=((v>>2)&7)*255/7;out[3*i+2]=(v&3)*85;
        } else out[3*i]=out[3*i+1]=out[3*i+2]=level(x,y)*85;
    }
    return out;
}
static void paint() {
    graphics_subpixel_preview(angle*3.14159265358979323846f/180,compare);
    const auto pixels=rgb();
    glClear(GL_COLOR_BUFFER_BIT);glEnable(GL_TEXTURE_2D);glBindTexture(GL_TEXTURE_2D,texture);
    glTexSubImage2D(GL_TEXTURE_2D,0,0,0,hardware.width,hardware.height,GL_RGB,GL_UNSIGNED_BYTE,pixels.data());
    glBegin(GL_QUADS);
    glTexCoord2f(0,1);glVertex2f(0,0);glTexCoord2f(1,1);glVertex2f(1,0);
    glTexCoord2f(1,0);glVertex2f(1,1);glTexCoord2f(0,0);glVertex2f(0,1);glEnd();
    glDisable(GL_TEXTURE_2D);glutSwapBuffers();
    if (frame_limit && ++frames>=frame_limit) glutLeaveMainLoop();
}
static void reshape(int w,int h) {
    double scale=std::min(double(w)/hardware.width,double(h)/hardware.height);
    int vw=int(hardware.width*scale),vh=int(hardware.height*scale);
    glViewport((w-vw)/2,(h-vh)/2,vw,vh);
    glMatrixMode(GL_PROJECTION);glLoadIdentity();glOrtho(0,1,0,1,-1,1);
    glMatrixMode(GL_MODELVIEW);glLoadIdentity();
}
static void title() {
    char name[180];snprintf(name,sizeof name,"Subpixel comparison - %.2f deg, %.1f deg/s%s - Space pause, Left/Right step, Up/Down speed",angle,speed,paused?" (paused)":"");
    glutSetWindowTitle(name);
}
static void key(unsigned char k,int,int) {
    if (k==27 || k=='q')glutLeaveMainLoop();
    if (k==' ') {paused=!paused;title();}
}
static void special(int k,int,int) {
    if (k==GLUT_KEY_LEFT || k==GLUT_KEY_RIGHT) {paused=true;angle+=k==GLUT_KEY_LEFT ? -.1f : .1f;}
    if (k==GLUT_KEY_UP) speed=std::min(90.0f,speed*2);
    if (k==GLUT_KEY_DOWN) speed=std::max(.1f,speed*.5f);
    title();glutPostRedisplay();
}
static void tick(int) {
    const auto now=std::chrono::steady_clock::now();
    if (!paused) angle=fmodf(angle+speed*std::chrono::duration<float>(now-last_frame).count(),360);
    last_frame=now;title();glutPostRedisplay();glutTimerFunc(33,tick,0);
}
static void disable_vsync() {
    // As in the Linux MFD, the timer limits repainting; desktop vsync must
    // not add compositor-dependent stalls to the slow-motion comparison.
    Display *display=glXGetCurrentDisplay();
    GLXDrawable drawable=glXGetCurrentDrawable();
    GLXContext context=glXGetCurrentContext();
    if (!display || !drawable || !context) return;
    int screen=DefaultScreen(display);glXQueryContext(display,context,GLX_SCREEN,&screen);
    const char *available=glXQueryExtensionsString(display,screen);
    if (!available) return;
    const std::string extensions=std::string(" ")+available+" ";
    if (extensions.find(" GLX_EXT_swap_control ")!=std::string::npos) {
        auto set=reinterpret_cast<PFNGLXSWAPINTERVALEXTPROC>(glXGetProcAddress(reinterpret_cast<const GLubyte*>("glXSwapIntervalEXT")));
        if (set) {set(display,drawable,0);return;}
    }
    if (extensions.find(" GLX_MESA_swap_control ")!=std::string::npos) {
        auto set=reinterpret_cast<PFNGLXSWAPINTERVALMESAPROC>(glXGetProcAddress(reinterpret_cast<const GLubyte*>("glXSwapIntervalMESA")));
        if (set) set(0);
    }
}
int main(int argc,char **argv) {
    try {
        bool mono=false,benchmark=false,check_only=false,view=false;
        std::string csv,image;graphics_benchmark_options options;float scale=0;
        for (int i=1; i<argc; ++i) {
            std::string arg=argv[i];auto next=[&]() {require(++i<argc,"Missing argument");return argv[i];};
            if (arg=="--mono")mono=true;else if (arg=="--rgb")mono=false;
            else if (arg=="--benchmark")benchmark=true;else if (arg=="--check-only")check_only=true;
            else if (arg=="--view")view=true;else if (arg=="--csv") {csv=next();benchmark=true;}
            else if (arg=="--pair") {
                std::string value=next();compare=1;
                while(compare<subpixel_methods && value!=subpixel_method_names[compare])++compare;
                require(compare<subpixel_methods,"Use --pair float, fixed16 or split");
            }
            else if (arg=="--image")image=next();
            else if (arg=="--angle") {angle=std::stof(next());require(std::isfinite(angle),"Invalid angle");angle=fmodf(angle,360);}
            else if (arg=="--speed") {speed=std::stof(next());require(std::isfinite(speed)&&speed>=0&&speed<=90,"Speed must be 0..90 degrees/sec");}
            else if (arg=="--scale") {scale=std::stof(next());require(std::isfinite(scale)&&scale>0&&scale<=8,"Scale must be 0..8");}
            else if (arg=="--frames") {frame_limit=std::stoi(next());require(frame_limit>0,"Frames must be positive");view=true;}
            else if (arg=="--ms") {options.batch_us=std::stod(next())*1000;require(std::isfinite(options.batch_us)&&options.batch_us>0&&options.batch_us<=1000000,"Use 0 < ms <= 1000");}
            else if (arg=="--iterations") {int n=std::stoi(next());require(n>0,"Iterations must be positive");options.iterations=n;}
            else if (arg=="--help") {
                std::cout<<"testsubpixel [--rgb|--mono] [--benchmark] [--csv FILE] [--check-only] [--view]\n"
                    "  [--image FILE.ppm] [--angle DEGREES] [--speed DEG/SEC] [--scale N]\n"
                    "  [--ms 5] [--iterations N] [--frames N] [--pair float|fixed16|split]\n"
                    "Default: animated preview. Triangles above, lines below; integer, fixed16, float.\n";return 0;
            } else throw std::runtime_error("Unknown argument: "+arg);
        }
        hardware=hardware_defaults((mono?2:8)*1024*1024);draw_setup(0);
        free(framebuffer);guarded.assign(bytes()+32,0xa5);framebuffer=guarded.data()+16;
        std::cout<<(mono?"Mono":"RGB332")<<' '<<hardware.width<<'x'<<hardware.height<<'\n';checks();fixed_checks();wrapper_checks();axis_line_checks();
        if (benchmark) {
            std::cout<<graphics_benchmark_clock_name()<<"; median of five batches; geometry precomputed; no clear/presentation in timing\n";
            FILE *out=csv.empty() ? stdout : fopen(csv.c_str(),"w");require(out,"Cannot open CSV");
            graphics_subpixel_benchmark(out,options);
            if (out!=stdout) {require(!fclose(out),"Cannot finish CSV");std::cout<<"CSV: "<<csv<<'\n';}
        }
        if (!image.empty()) {
            graphics_subpixel_preview(angle*3.14159265358979323846f/180,compare);const auto pixels=rgb();
            std::ofstream out(image,std::ios::binary);out<<"P6\n"<<hardware.width<<' '<<hardware.height<<"\n255\n";
            out.write(reinterpret_cast<const char*>(pixels.data()),pixels.size());require(bool(out),"Cannot save image");
        }
        if (view || (!benchmark && !check_only && image.empty())) {
            int n=1;char *args[]={argv[0],nullptr};glutInit(&n,args);
            glutSetOption(GLUT_ACTION_ON_WINDOW_CLOSE,GLUT_ACTION_CONTINUE_EXECUTION);glutInitDisplayMode(GLUT_DOUBLE|GLUT_RGB);
            if (!scale)scale=mono?4:1;
            glutInitWindowSize(int(hardware.width*scale),int(hardware.height*scale));glutCreateWindow("Subpixel comparison");
            disable_vsync();
            glGenTextures(1,&texture);glBindTexture(GL_TEXTURE_2D,texture);glPixelStorei(GL_UNPACK_ALIGNMENT,1);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
            glTexImage2D(GL_TEXTURE_2D,0,GL_RGB8,hardware.width,hardware.height,0,GL_RGB,GL_UNSIGNED_BYTE,nullptr);
            glutDisplayFunc(paint);glutReshapeFunc(reshape);glutKeyboardFunc(key);glutSpecialFunc(special);
            last_frame=std::chrono::steady_clock::now();title();glutTimerFunc(33,tick,0);glutMainLoop();
        }
        return 0;
    } catch (const std::exception &e) {std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}
}
