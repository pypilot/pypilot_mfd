/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#include "draw.h"
#include "graphics_benchmark.h"
#include <GL/freeglut.h>
#include <algorithm>
#include <array>
#include <ctime>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <stdexcept>
#include <string>
#include <vector>

extern uint8_t *framebuffer;
using Line=benchmark_line;
static const char *methods[]={"pixels","triangles","scanlines"};
static const auto &scenes=benchmark_line_names;
static std::array<thick_line_function,3> functions;
static std::vector<uint8_t> guarded;
static int scene_index, shown_width=1, rotation;
static unsigned calls;
static double milliseconds=5;
static std::filesystem::path images, csv;
static bool view, check_only;
static GLuint textures[3];

static void require(bool condition,const char *message) {if(!condition) throw std::runtime_error(message);}
static int logical_width() {return rotation%2?hardware.height:hardware.width;}
static int logical_height() {return rotation%2?hardware.width:hardware.height;}
static Line line_case(int which) {
    return graphics_benchmark_line(logical_width(),logical_height(),which);
}
static void draw(thick_line_function fn,Line l,int width) {fn(l.x0,l.y0,l.x1,l.y1,width);}
static unsigned level(int x,int y) {
    int i=y*hardware.width+x;
    return hardware_is_rgb()?framebuffer[i]>>5:(framebuffer[i/4]>>(2*(i%4)))&3;
}
static std::vector<unsigned> levels() {
    std::vector<unsigned> result(hardware.width*hardware.height);
    for(int y=0;y<hardware.height;++y) for(int x=0;x<hardware.width;++x) result[y*hardware.width+x]=level(x,y);
    return result;
}
static std::vector<unsigned> render(int method,Line l,int width) {
    draw_clear(true);draw_color(TEXT_COLOR);draw(functions[method],l,width);return levels();
}
static void guard_check() {
    for(size_t i=0;i<16;++i) require(guarded[i]==0xa5 && guarded[guarded.size()-1-i]==0xa5,"Framebuffer guard overwritten");
}
static void checks() {
    const int maximum=hardware_is_rgb()?7:3;
    draw_setup(0);
    for(int method:{0,2}) {
        for(int width=1;width<=10;++width) {
            render(method,{20,40,80,40},width);
            int rows=0;
            for(int y=0;y<hardware.height;++y) if(level(50,y)) ++rows;
            require(rows==(width|1),"Horizontal width/support is wrong");
            require(level(20,40)==unsigned(maximum) && level(80,40)==unsigned(maximum),"Endpoints missing");
            require(!level(19,40) && !level(81,40),"Cap extends past endpoint pixels");
            for(int d=0;d<15;++d) require(level(50,40-d)==level(50,40+d),"Horizontal stroke is not centered");
            render(method,{40,20,40,80},width);
            int columns=0;
            for(int x=0;x<hardware.width;++x) if(level(x,50)) ++columns;
            require(columns==(width|1),"Vertical width/support is wrong");
            for(int d=0;d<15;++d) require(level(40-d,50)==level(40+d,50),"Vertical stroke is not centered");
        }
        for(int width:{0,-1,5}) {
            auto a=render(method,{40,40,40,40},width);
            require(std::all_of(a.begin(),a.end(),[](unsigned v){return !v;}),"Degenerate stroke should match baseline's no-op");
        }
        for(int width:{0,-1}) {
            auto a=render(method,{20,20,80,60},width);
            require(std::all_of(a.begin(),a.end(),[](unsigned v){return !v;}),"Invalid width drew pixels");
        }
    }
    const int old_rotation=rotation;
    for(rotation=0;rotation<4;++rotation) {
        draw_setup(rotation);
        std::vector<Line> lines;
        for(int i=0;i<6;++i) lines.push_back(line_case(i));
        lines.push_back({-20,10,logical_width()+20,logical_height()-10});
        lines.push_back({10,-20,logical_width()-10,logical_height()+20});
        lines.push_back({-30,-30,-10,-10});
        for(const auto &line:lines) for(int width=1;width<=10;++width) {
            auto a=render(0,line,width),b=render(2,line,width);
            for(size_t i=0;i<a.size();++i)
                require(std::abs(int(a[i])-int(b[i]))<=1,"Pixel/scanline coverage differs by more than one quantization level");
            const int steps=std::gcd(std::abs(line.x1-line.x0),std::abs(line.y1-line.y0));
            for(int i=0;i<=steps;++i) {
                int x=line.x0+i*(line.x1-line.x0)/steps, y=line.y0+i*(line.y1-line.y0)/steps, old_x=x;
                if(rotation==1) {x=hardware.width-y-1;y=old_x;}
                else if(rotation==2) {x=hardware.width-x-1;y=hardware.height-y-1;}
                else if(rotation==3) {x=y;y=hardware.height-old_x-1;}
                if(x>=0 && y>=0 && x<hardware.width && y<hardware.height) {
                    const int index=y*hardware.width+x;
                    require(a[index]==unsigned(maximum) && b[index]==unsigned(maximum),"Centerline pixel is missing/dim or rotation is wrong");
                }
            }
            for(int method:{0,2}) {
                auto forward=method==0?a:b;
                auto reverse=render(method,{line.x1,line.y1,line.x0,line.y0},width);
                require(forward==reverse,"Reversing endpoints changed a corrected stroke");
                guard_check();
            }
        }
        // The production entry point currently selects the pixel implementation.
        for(int i=0;i<6;++i) for(int width=1;width<=10;++width) {
            auto expected=render(0,line_case(i),width);
            draw_clear(true);draw_color(TEXT_COLOR);draw(draw_thick_line,line_case(i),width);
            require(expected==levels(),"Default renderer no longer matches pixel implementation");guard_check();
        }
    }
    rotation=old_rotation;draw_setup(rotation);
    std::cout<<"PASS: centered widths 1-10, axes, endpoint reversal, clipping, guards, all rotations, coverage agreement and selected default\n";
}
static void benchmark() {
    std::ofstream file;
    if(!csv.empty()) {file.open(csv);require(bool(file),"Cannot open CSV");}
    auto header="scene,width,pixels_us,triangles_us,scanlines_us,pixels_ink,triangles_ink,scanlines_ink,pixels_area,triangles_area,scanlines_area\n";
    std::cout<<"Render-only, hot framebuffer; thread CPU time, median of 5 batches; clear/presentation excluded. ";
#ifdef __OPTIMIZE_SIZE__
    std::cout<<"Compiled -Os.\n";
#elif defined(__OPTIMIZE__)
    std::cout<<"Compiled optimized (see build flags).\n";
#else
    std::cout<<"UNOPTIMIZED: do not compare with optimized target results.\n";
#endif
    std::cout<<header;if(file)file<<header;
    for(int scene=0;scene<6;++scene) for(int width=1;width<=10;++width) {
        std::array<unsigned,3> ink{};
        std::array<double,3> area{};
        double times[3];
        thick_benchmark_case cases[3];
        graphics_benchmark_job jobs[3];
        const auto line=line_case(scene);
        for(int method=0;method<3;++method) {
            const auto picture=render(method,line,width);
            for(unsigned v:picture) {ink[method]+=v!=0;area[method]+=double(v)/(hardware_is_rgb()?7:3);}
            cases[method]={functions[method],line,width};
            jobs[method]={graphics_benchmark_thick_draw,&cases[method]};
        }
        graphics_benchmark_measure(jobs,3,times,{milliseconds*1000,calls});
        auto row=[&](std::ostream &out) {
            out<<scenes[scene]<<','<<width<<std::fixed<<std::setprecision(3);
            for(double time:times) out<<','<<time;
            for(auto value:ink)out<<','<<value;
            for(auto value:area)out<<','<<value;
            out<<'\n';
        };
        row(std::cout);if(file)row(file);
    }
}
static std::vector<uint8_t> rgb_image() {
    std::vector<uint8_t> image(hardware.width*hardware.height*3);
    for(int i=0;i<hardware.width*hardware.height;++i) {
        if(hardware_is_rgb()) {
            unsigned v=framebuffer[i],r=v>>5,g=(v>>2)&7;
            image[3*i]=(r<<5)|(r<<2)|(r>>1);image[3*i+1]=(g<<5)|(g<<2)|(g>>1);image[3*i+2]=(v&3)*85;
        } else image[3*i]=image[3*i+1]=image[3*i+2]=((framebuffer[i/4]>>(2*(i%4)))&3)*85;
    }
    return image;
}
static void panel(int method,int width) {
    draw_clear(true);draw_color(TEXT_COLOR);draw(functions[method],line_case(scene_index),width);
    int font=12;draw_set_font(font);draw_text(3,2,std::string(methods[method])+"  width "+std::to_string(width));
}
static void save_images() {
    std::filesystem::create_directories(images);
    const int w=hardware.width,h=hardware.height;
    std::vector<uint8_t> atlas(3*w*10*h*3);
    for(int width=1;width<=10;++width) for(int method=0;method<3;++method) {
        panel(method,width);const auto pixels=rgb_image();
        for(int y=0;y<h;++y) std::memcpy(atlas.data()+(((width-1)*h+y)*3*w+method*w)*3,pixels.data()+y*w*3,w*3);
    }
    auto path=images/((hardware_is_rgb()?std::string("rgb-"):"mono-")+scenes[scene_index]+".ppm");
    std::ofstream file(path,std::ios::binary);file<<"P6\n"<<3*w<<' '<<10*h<<"\n255\n";
    file.write(reinterpret_cast<const char*>(atlas.data()),atlas.size());require(bool(file),"Cannot save image");
    std::cout<<"Image: "<<path<<" (columns: pixels, triangles, scanlines; rows: widths 1-10)\n";
}
static void repaint() {
    glClear(GL_COLOR_BUFFER_BIT);glEnable(GL_TEXTURE_2D);
    for(int method=0;method<3;++method) {
        panel(method,shown_width);auto image=rgb_image();glBindTexture(GL_TEXTURE_2D,textures[method]);
        glTexSubImage2D(GL_TEXTURE_2D,0,0,0,hardware.width,hardware.height,GL_RGB,GL_UNSIGNED_BYTE,image.data());
        glBegin(GL_QUADS);
        glTexCoord2f(0,1);glVertex2f(method,0);glTexCoord2f(1,1);glVertex2f(method+1,0);
        glTexCoord2f(1,0);glVertex2f(method+1,1);glTexCoord2f(0,0);glVertex2f(method,1);
        glEnd();
    }
    glDisable(GL_TEXTURE_2D);glutSwapBuffers();
}
static void reshape(int w,int h) {
    double scale=std::min(double(w)/(3*hardware.width),double(h)/hardware.height);
    int width=int(3*hardware.width*scale),height=int(hardware.height*scale);
    glViewport((w-width)/2,(h-height)/2,width,height);
    glMatrixMode(GL_PROJECTION);glLoadIdentity();glOrtho(0,3,0,1,-1,1);
    glMatrixMode(GL_MODELVIEW);glLoadIdentity();
}
static void title() {
    std::string value=std::string("Thick lines - ")+scenes[scene_index]+" - width "+std::to_string(shown_width)+" (Up/Down width; Space case; Esc quit)";
    glutSetWindowTitle(value.c_str());glutPostRedisplay();
}
static void key(unsigned char key,int,int) {
    if(key==27 || key=='q')glutLeaveMainLoop();
    else if(key==' ') {scene_index=(scene_index+1)%6;title();}
}
static void special(int key,int,int) {
    if(key==GLUT_KEY_UP || key==GLUT_KEY_RIGHT) shown_width=shown_width%10+1;
    if(key==GLUT_KEY_DOWN || key==GLUT_KEY_LEFT) shown_width=(shown_width+8)%10+1;
    title();
}
int main(int argc,char **argv) {
    try {
        bool mono=false;
        for(int i=1;i<argc;++i) {
            std::string arg=argv[i];auto next=[&]() {if(++i==argc)throw std::runtime_error("Missing argument");return argv[i];};
            if(arg=="--mono")mono=true;else if(arg=="--rgb")mono=false;
            else if(arg=="--view")view=true;else if(arg=="--check-only")check_only=true;
            else if(arg=="--images")images=next();else if(arg=="--csv")csv=next();
            else if(arg=="--rotation") {rotation=std::stoi(next());require(rotation>=0&&rotation<=3,"Rotation must be 0..3");}
            else if(arg=="--width") {shown_width=std::stoi(next());require(shown_width>=1&&shown_width<=10,"Width must be 1..10");}
            else if(arg=="--iterations") {int n=std::stoi(next());require(n>0,"Iterations must be positive");calls=n;}
            else if(arg=="--ms") {milliseconds=std::stod(next());require(std::isfinite(milliseconds)&&milliseconds>0&&milliseconds<=1000,"Use 0 < ms <= 1000");}
            else if(arg=="--case") {
                std::string name=next();int i=0;for(;i<6&&name!=scenes[i];++i){}require(i<6,"Unknown case");scene_index=i;
            } else if(arg=="--help") {
                std::cout<<"testthicklines [--mono|--rgb] [--view] [--check-only] [--images DIR] [--csv FILE]\n"
                    "  [--width 1..10] [--rotation 0..3] [--ms 5] [--iterations N]\n"
                    "  [--case diagonal|opposite|horizontal|vertical|shallow|steep]\n"
                    "Benchmark covers all cases/widths; --case chooses the image/view scene.\n";return 0;
            } else throw std::runtime_error("Unknown option: "+arg);
        }
        hardware=hardware_defaults((mono?2:8)*1024*1024);draw_setup(rotation);
        const size_t bytes=hardware.width*hardware.height/(mono?4:1);
        free(framebuffer);guarded.assign(bytes+32,0xa5);framebuffer=guarded.data()+16;
        for(int i=0;i<3;++i)functions[i]=draw_thick_line_implementation(thick_line_method(i));
        std::cout<<(mono?"Mono 2bpp ":"RGB332 ")<<hardware.width<<'x'<<hardware.height<<", rotation "<<rotation<<'\n';
        checks();if(!check_only)benchmark();if(!images.empty())save_images();
        if(view) {
            int n=1;char *args[]={argv[0],nullptr};glutInit(&n,args);
            glutSetOption(GLUT_ACTION_ON_WINDOW_CLOSE,GLUT_ACTION_CONTINUE_EXECUTION);
            glutInitDisplayMode(GLUT_DOUBLE|GLUT_RGB);int w=mono?1536:1440;
            glutInitWindowSize(w,int(double(w)*hardware.height/(3*hardware.width)));glutCreateWindow("Thick lines");
            glGenTextures(3,textures);glPixelStorei(GL_UNPACK_ALIGNMENT,1);
            for(GLuint texture:textures) {glBindTexture(GL_TEXTURE_2D,texture);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);glTexImage2D(GL_TEXTURE_2D,0,GL_RGB8,hardware.width,hardware.height,0,GL_RGB,GL_UNSIGNED_BYTE,nullptr);}
            glutDisplayFunc(repaint);glutReshapeFunc(reshape);glutKeyboardFunc(key);glutSpecialFunc(special);title();glutMainLoop();
        }
        return 0;
    } catch(const std::exception &e) {std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}
}
