/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#pragma once
#include "draw.h"
#include <cstdio>

// Shared Linux/ESP32 workload and timing code without GLUT or file dependencies.
struct graphics_benchmark_job {
    void (*draw)(const void *, unsigned);
    const void *context;
    unsigned period=1; // keep full pose cycles when calibrating different methods
};
struct graphics_benchmark_options {
    double batch_us=5000;
    unsigned iterations=0; // zero calibrates automatically
};
// Up to four methods, median of five batches, rotating order between batches.
void graphics_benchmark_measure(const graphics_benchmark_job *jobs, unsigned methods,
                                double *us, graphics_benchmark_options options={});
const char *graphics_benchmark_clock_name();
double graphics_benchmark_time_us();
void graphics_benchmark_pause();

struct benchmark_line { int x0,y0,x1,y1; };
extern const char *const benchmark_line_names[6];
benchmark_line graphics_benchmark_line(int width,int height,int scene);
struct thick_benchmark_case {
    thick_line_function fn;
    benchmark_line line;
    int width;
};
void graphics_benchmark_thick_draw(const void *context,unsigned index);

enum subpixel_method { subpixel_integer,subpixel_fixed16,subpixel_float,subpixel_split,subpixel_methods };
extern const char *const subpixel_method_names[subpixel_methods];
struct subpixel_pose {
    float p[6],line[4];
    int rounded[6],rounded_line[4];
    int16_t q16[6],line16[4];
};
struct subpixel_benchmark_case { subpixel_pose poses[64]; };
void graphics_subpixel_pose(subpixel_pose &pose,float cx,float cy,float radius,float angle);
void graphics_subpixel_prepare(subpixel_benchmark_case &scene,float cx,float cy,float radius);
// Triangles then lines, each in subpixel_method order.
extern const decltype(graphics_benchmark_job::draw) graphics_subpixel_draw[2*subpixel_methods];
// Triangles above lines. -1 shows integer/fixed16/float; otherwise
// compare integer (left) with the selected method (right).
void graphics_subpixel_preview(float angle,int compare=-1);
void graphics_subpixel_benchmark(FILE *out,graphics_benchmark_options options={});
