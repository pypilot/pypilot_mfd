/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#include "graphics_benchmark.h"
#include <algorithm>
#include <cmath>
#include <ctime>
#ifndef __linux__
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#endif

double graphics_benchmark_time_us()
{
#ifdef __linux__
    timespec t{}; clock_gettime(CLOCK_THREAD_CPUTIME_ID,&t);
    return t.tv_sec*1e6+t.tv_nsec*1e-3;
#else
    return double(esp_timer_get_time());
#endif
}
const char *graphics_benchmark_clock_name()
{
#ifdef __linux__
    return "Linux thread CPU time";
#else
    return "ESP elapsed time (includes interrupts/preemption)";
#endif
}
void graphics_benchmark_pause()
{
#ifndef __linux__
    // Let the idle task service the watchdog; excluded from each timed batch.
    vTaskDelay(1);
#endif
}
static double timed(graphics_benchmark_job job,unsigned count)
{
    const double start=graphics_benchmark_time_us();
    for (unsigned i=0; i<count; ++i) job.draw(job.context,i);
    return graphics_benchmark_time_us()-start;
}
void graphics_benchmark_measure(const graphics_benchmark_job *jobs,unsigned methods,
                                double *us,graphics_benchmark_options options)
{
    if (!methods || methods>4) return;
    double samples[4][5]; unsigned repetitions[4];
    for (unsigned m=0; m<methods; ++m) {
        const unsigned period=jobs[m].period;
        unsigned n=options.iterations ? ((options.iterations-1)/period+1)*period : period;
        draw_clear(true); draw_color(TEXT_COLOR); jobs[m].draw(jobs[m].context,0);
        if (!options.iterations) {
            for (;;) {
                graphics_benchmark_pause();
                if (timed(jobs[m],n)>=options.batch_us || n>=(1u<<22)) break;
                n*=2;
            }
        }
        repetitions[m]=n;
    }
    for (unsigned trial=0; trial<5; ++trial) for (unsigned order=0; order<methods; ++order) {
        const unsigned m=(trial+order)%methods;
        draw_clear(true); draw_color(TEXT_COLOR); jobs[m].draw(jobs[m].context,0);
        graphics_benchmark_pause();
        samples[m][trial]=timed(jobs[m],repetitions[m])/repetitions[m];
    }
    for (unsigned m=0; m<methods; ++m) {
        std::sort(samples[m],samples[m]+5); us[m]=samples[m][2];
    }
}

const char *const benchmark_line_names[6]={"diagonal","opposite","horizontal","vertical","shallow","steep"};
benchmark_line graphics_benchmark_line(int w,int h,int scene)
{
    const int m=24;
    switch (scene) {
    case 0:return {m,m,w-1-m,h-1-m};
    case 1:return {m,h-1-m,w-1-m,m};
    case 2:return {m,h/2,w-1-m,h/2};
    case 3:return {w/2,m,w/2,h-1-m};
    case 4:return {m,h/2-8,w-1-m,h/2+8};
    default:return {w/2-8,m,w/2+8,h-1-m};
    }
}
void graphics_benchmark_thick_draw(const void *context,unsigned)
{
    const auto &c=*static_cast<const thick_benchmark_case*>(context);
    c.fn(c.line.x0,c.line.y0,c.line.x1,c.line.y1,c.width);
}

void graphics_subpixel_pose(subpixel_pose &pose,float cx,float cy,float radius,float angle)
{
    const float s=sinf(angle),c=cosf(angle);
    const float x[3]={radius,-radius*.65f,-radius*.65f};
    const float y[3]={0,radius*.55f,-radius*.55f};
    for (int i=0; i<3; ++i) {
        pose.p[2*i]=cx+c*x[i]-s*y[i];
        pose.p[2*i+1]=cy+s*x[i]+c*y[i];
        pose.rounded[2*i]=int(lroundf(pose.p[2*i]));
        pose.rounded[2*i+1]=int(lroundf(pose.p[2*i+1]));
    }
    for (int i=0;i<6;++i) {
        pose.q16[i]=int16_t(lroundf(pose.p[i]*DRAW_FIXED_SCALE));
    }
    pose.line[0]=cx+c*radius; pose.line[1]=cy+s*radius;
    pose.line[2]=cx-c*radius; pose.line[3]=cy-s*radius;
    for (int i=0; i<4; ++i) {
        pose.rounded_line[i]=int(lroundf(pose.line[i]));
        pose.line16[i]=int16_t(lroundf(pose.line[i]*DRAW_FIXED_SCALE));
    }
}
void graphics_subpixel_prepare(subpixel_benchmark_case &scene,float cx,float cy,float radius)
{
    for (unsigned i=0; i<64; ++i)
        graphics_subpixel_pose(scene.poses[i],cx,cy,radius,.173f+i*6.28318530718f/64);
}
static void triangle_int(const void *context,unsigned i)
{
    const auto *p=static_cast<const subpixel_benchmark_case*>(context)->poses[i&63].rounded;
    draw_triangle(p[0],p[1],p[2],p[3],p[4],p[5]);
}
static void triangle_fp(const void *context,unsigned i)
{
    const auto *p=static_cast<const subpixel_benchmark_case*>(context)->poses[i&63].p;
    draw_triangle_fp(p[0],p[1],p[2],p[3],p[4],p[5]);
}
static void line_int(const void *context,unsigned i)
{
    const auto *p=static_cast<const subpixel_benchmark_case*>(context)->poses[i&63].rounded_line;
    draw_line(p[0],p[1],p[2],p[3]);
}
static void line_fp(const void *context,unsigned i)
{
    const auto *p=static_cast<const subpixel_benchmark_case*>(context)->poses[i&63].line;
    draw_line_fp(p[0],p[1],p[2],p[3]);
}
static void triangle_fixed16(const void *context,unsigned i) {
    const auto *p=static_cast<const subpixel_benchmark_case*>(context)->poses[i&63].q16;
    draw_triangle_fixed16(p[0],p[1],p[2],p[3],p[4],p[5]);
}
static void line_fixed16(const void *context,unsigned i) {
    const auto *p=static_cast<const subpixel_benchmark_case*>(context)->poses[i&63].line16;
    draw_line_fixed16(p[0],p[1],p[2],p[3]);
}
static void triangle_split(const void *context,unsigned i) {
    const auto *p=static_cast<const subpixel_benchmark_case*>(context)->poses[i&63].q16;
    draw_triangle_split_fixed16(p[0],p[1],p[2],p[3],p[4],p[5]);
}
const char *const subpixel_method_names[subpixel_methods]={"integer","fixed16","float","split"};
const decltype(graphics_benchmark_job::draw) graphics_subpixel_draw[2*subpixel_methods]={
    triangle_int,triangle_fixed16,triangle_fp,triangle_split,
    line_int,line_fixed16,line_fp,line_fixed16};

void graphics_subpixel_preview(float angle,int compare)
{
    const int w=hardware.width,h=hardware.height;
    draw_clear(true); draw_color(TEXT_COLOR);
    int font=hardware_is_rgb() ? 16 : 8; draw_set_font(font);
    const int methods[]={subpixel_integer,subpixel_fixed16,subpixel_float};
    const int columns=compare<0?3:2,cell=w/columns;
    const float radius=std::min(cell*.5f-8,h*.25f-font-4);
    for (int row=0; row<2; ++row) for (int column=0; column<columns; ++column) {
        const int method=compare<0?methods[column]:(column?compare:subpixel_integer);
        const int x=column*cell, y=row*h/2;
        draw_text(x+2,y+2,subpixel_method_names[row&&method==subpixel_split?subpixel_fixed16:method]);
        subpixel_pose pose;
        graphics_subpixel_pose(pose,x+cell*.5f,y+h*.25f+font*.5f,radius,angle);
        const auto *p=pose.p; const auto *i=pose.rounded;
        const auto *q16=pose.q16;
        if (!row) {
            switch(method) {
            case subpixel_integer:draw_triangle(i[0],i[1],i[2],i[3],i[4],i[5]);break;
            case subpixel_float:draw_triangle_fp(p[0],p[1],p[2],p[3],p[4],p[5]);break;
            case subpixel_fixed16:draw_triangle_fixed16(q16[0],q16[1],q16[2],q16[3],q16[4],q16[5]);break;
            case subpixel_split:draw_triangle_split_fixed16(q16[0],q16[1],q16[2],q16[3],q16[4],q16[5]);break;
            }
        } else {
            p=pose.line; i=pose.rounded_line;
            q16=pose.line16;
            switch(method) {
            case subpixel_integer:draw_line(i[0],i[1],i[2],i[3]);break;
            case subpixel_float:draw_line_fp(p[0],p[1],p[2],p[3]);break;
            case subpixel_split:case subpixel_fixed16:draw_line_fixed16(q16[0],q16[1],q16[2],q16[3]);break;
            }
        }
    }
}

void graphics_subpixel_benchmark(FILE *out,graphics_benchmark_options options)
{
    // Fixed storage also fits the firmware benchmark without using task stack
    // for the 64 poses. Geometry/direct Q4 preparation is outside timing;
    // the float line wrapper's conversion remains inside the timed call.
    static subpixel_benchmark_case scene;
    const float size=std::min(hardware.width,hardware.height);
    const float radii[]={8,size*.15f,size*.35f};
    fprintf(out,"primitive,radius,integer_us,fixed16_us,float_us,split_us\n");
    for (float radius:radii) {
        graphics_subpixel_prepare(scene,hardware.width*.5f+.25f,hardware.height*.5f+.25f,radius);
        for (unsigned kind=0; kind<2; ++kind) {
            graphics_benchmark_job jobs[subpixel_methods];
            const unsigned methods=kind?3:4; // no new line algorithm in the split experiment
            for(unsigned m=0;m<methods;++m) jobs[m]={graphics_subpixel_draw[kind*subpixel_methods+m],&scene,64};
            double us[subpixel_methods]; graphics_benchmark_measure(jobs,methods,us,options);
            fprintf(out,"%s,%.2f",kind ? "line" : "triangle",radius);
            for(unsigned m=0;m<methods;++m)fprintf(out,",%.3f",us[m]);
            if(kind)fprintf(out,",");
            fprintf(out,"\n");
            fflush(out);
        }
    }
}
