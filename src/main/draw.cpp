/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include <math.h>
#ifndef __linux__
#include <Arduino.h>

#else

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#define PROGMEM

#endif

#include <sys/time.h>
#include <string>
#include <list>
#include <map>

#include "settings.h"
#include "draw.h"
#include "extio.h"


#include "font_storage.h"


#define GRAYS 8 // 8 shades for each color
// for now 256 entrees, could make it less
static uint8_t palette[COLOR_COUNT][GRAYS];
static uint8_t color;

uint8_t *framebuffer;
static int rotation;

#include "jlx256160.h"
#include "rgb_lcd.h"

static void clear_glyph_cache();

void draw_setup(int r)
{
    if (rotation != r) clear_glyph_cache();
    rotation = r;
    // Display settings rebuild the layout, but the selected hardware is fixed
    // for this boot. Keep its panel and framebuffers across those rebuilds.
    static bool initialized;
    if (initialized) return;
    if (hardware_is_rgb()) rgb_draw_setup(r);
    else jlx_draw_setup(r);
    initialized = true;
}

// Select a renderer once per public drawing operation. The template removes
// display tests from pixel/scanline loops and preserves constant strides.
#ifndef MFD_THICK_LINE_METHOD
#define MFD_THICK_LINE_METHOD 0 // 0: pixels, 1: original triangles, 2: scanlines
#endif
#ifdef MFD_TRIANGLE_AUDIT
static draw_write_observer write_observer;
void draw_observe_writes(draw_write_observer observer) { write_observer=observer; }
#endif
template<bool RGB>
struct renderer {
    static constexpr int width = RGB ? RGB_LCD_WIDTH : JLX_LCD_WIDTH;
    static constexpr int height = RGB ? RGB_LCD_HEIGHT : JLX_LCD_HEIGHT;

    static inline void putpixel(int x, int y, uint8_t c) {
#ifdef MFD_TRIANGLE_AUDIT
        if(write_observer && c && x>=0 && x<width && y>=0 && y<height)
            write_observer(false,x,y,1);
#endif
        if constexpr (RGB) rgb_putpixel(x, y, c);
        else jlx_putpixel(x, y, c);
    }
    static inline void draw_scanline(int x, int y, int value, int count) {
        if (y < 0 || y >= height || count <= 0) return;
        if (x < 0) { count += x; x = 0; }
        count = std::min(count, width - x);
        if (count <= 0) return;
#ifdef MFD_TRIANGLE_AUDIT
        if(write_observer)write_observer(true,x,y,count);
#endif
        if constexpr (RGB) rgb_draw_scanline(x, y, value, count);
        else jlx_draw_scanline(x, y, value, count);
    }
    static inline void invert_scanline(int x, int y, int count) {
        if constexpr (RGB) rgb_invert_scanline(x, y, count);
        else jlx_invert_scanline(x, y, count);
    }
    static void convert_coords(int &x, int &y);
    static void draw_line_fixed16(int16_t x0,int16_t y0,int16_t x1,int16_t y1);
    template<unsigned Passes=3>
    static void draw_triangle_fixed16(int16_t x0,int16_t y0,int16_t x1,int16_t y1,int16_t x2,int16_t y2);
    static void draw_triangle_split_fixed16(int16_t x0,int16_t y0,int16_t x1,int16_t y1,int16_t x2,int16_t y2);
    static void draw_line(int x0, int y0, int x1, int y1, bool convert = true);
    static void draw_line_shaded(int x0,int y0,int x1,int y1,uint8_t shade);
    template<int Method = MFD_THICK_LINE_METHOD>
    static void draw_thick_line(int x0, int y0, int x1, int y1, int wd);
    static void draw_thick_line_pixels(int x0, int y0, int x1, int y1, int wd);
    static void draw_thick_line_scanlines(int x0, int y0, int x1, int y1, int wd);
    static void draw_circle_thin(int xm, int ym, int r);
    static void draw_circle_orig(int xm, int ym, int r, int th);
    static void draw_circle(int xm, int ym, int r, int th);
    static void draw_flat_tri(int x1, int y1, int x2, int x3, int y2);
    static void draw_tri(int x1, int y1, int x2, int y2, int x3, int y3);
    static void draw_triangle(int x1, int y1, int x2, int y2, int x3, int y3);
    template<bool Clip> static void render_glyph_runs(const uint8_t *data, int sz, int x, int y, int w);
    static void draw_box(int x0, int y0, int w, int h, bool invert);
    static int render_glyph(char c, int x, int y);
    static void draw_text(int x, int y, const std::string &str);
    static void draw_text_fixed16(int16_t x,int16_t y,const std::string &str);
#ifdef MFD_THICK_LINE_BENCHMARK
    static void draw_text_previous_fixed16(int16_t x,int16_t y,const std::string &str);
    template<int Rotation> static void draw_text_fractional_previous(int x,int y,int fx,int fy,const std::string &str);
#endif
};

#include "draw_fp.h"
#include "draw_fixed.h"
#include "draw_triangle_split.h"

void draw_clear(bool on)
{
    if (hardware_is_rgb()) rgb_draw_clear(on);
    else jlx_draw_clear(on);
}

void draw_send_buffer()
{
    if (hardware_is_rgb()) rgb_draw_send_buffer();
    else jlx_draw_send_buffer();
}

#define putpixeli(x, y, c) putpixel(x, y, ((GRAYS-1)-(c)))

template<bool RGB>
void renderer<RGB>::convert_coords(int &x, int &y)
{
    switch(rotation) {
    case 3: {
        int t = x;
        x = y;
        y = height - t - 1;
    } break;
    case 2: // rotate 180
        x = width - x - 1;
        y = height - y - 1;
        break;
    case 1: {
        int t = x;
        x = width - y - 1;
        y = t;
    } break;
    default: // no conversion
        break;
    }
}

template<bool RGB>
void renderer<RGB>::draw_line(int x0, int y0, int x1, int y1, bool convert)
{
    if(convert) {
        convert_coords(x0, y0);
        convert_coords(x1, y1);
    }
    
    // http://members.chello.at/~easyfilter/bresenham.c
    /* draw a black (0) anti-aliased line on white (255) background */
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, x2;
    long dx = abs(x1-x0), dy = abs(y1-y0), err = dx*dx+dy*dy;
    long e2 = err == 0 ? 1 : 0xffff7fl/sqrtf(err);     /* multiplication factor */

    dx *= e2; dy *= e2; err = dx-dy;                       /* error value e_xy */
    for ( ; ; ){                                                 /* pixel loop */
        putpixeli(x0,y0,abs(err-dx+dy)>>21);
        e2 = err; x2 = x0;
        if (2*e2 >= -dx) {                                            /* x step */
            if (x0 == x1) break;
            if (e2+dy < 0xff0000l) putpixeli(x0,y0+sy,(e2+dy)>>21);
            err -= dy; x0 += sx;
        }
        if (2*e2 <= dy) {                                             /* y step */
            if (y0 == y1) break;
            if (dx-e2 < 0xff0000l) putpixeli(x2+sx,y0,(dx-e2)>>21);
            err += dx; y0 += sy;
        }
    }
}

#define MAX(a, b) ((a>b) ? (a) : (b))
#define MIN(a, b) ((a<b) ? (a) : (b))
namespace {
// Centered strokes, with endpoint pixels included and flat caps. Coverage
// falls from 1 to 0 across a one-pixel fringe on the outer edges. Both new
// implementations use this geometry; no internal diagonal is antialiased.
struct thick_stroke {
    float x, y, ux, uy, nx, ny, length, radius;
    int left, right, top, bottom;
    bool init(int x0, int y0, int x1, int y1, int thickness, int width, int height) {
        if (thickness <= 0 || (x0 == x1 && y0 == y1)) return false;
        // Reversed calls must traverse the identical pixel/rounding sequence.
        if (x1 < x0 || (x1 == x0 && y1 < y0)) { std::swap(x0,x1); std::swap(y0,y1); }
        x=x0; y=y0;
        const float dx=float(x1)-x, dy=float(y1)-y;
        length=sqrtf(dx*dx+dy*dy);
        const float inverse=1.0f/length;
        ux=dx*inverse; uy=dy*inverse; nx=-uy; ny=ux;
        radius=(float(thickness)+1)*.5f;
        const float ex=fabsf(nx)*radius+fabsf(ux), ey=fabsf(ny)*radius+fabsf(uy);
        const float low_x=std::max(0.0f,std::min(x,float(x1))-ex);
        const float high_x=std::min(float(width-1),std::max(x,float(x1))+ex);
        const float low_y=std::max(0.0f,std::min(y,float(y1))-ey);
        const float high_y=std::min(float(height-1),std::max(y,float(y1))+ey);
        if (low_x > high_x || low_y > high_y) return false;
        left=int(ceilf(low_x)); right=int(floorf(high_x));
        top=int(ceilf(low_y)); bottom=int(floorf(high_y));
        return left<=right && top<=bottom;
    }
    uint8_t coverage(float across, float along) const {
        const float c=std::min(radius-fabsf(across),std::min(along+1,length+1-along));
        if (c<=0) return 0;
        if (c>=1) return GRAYS-1;
        return uint8_t(c*(GRAYS-1)+.5f);
    }
};

// Intersect a horizontal row with lower <= a*x+b <= upper. The reciprocal is
// prepared once per stroke, so no division is needed in the scanline loop.
inline bool stroke_interval(float a, float inverse, float b, float lower, float upper,
                     float &left, float &right)
{
    if (a==0) return b>=lower && b<=upper;
    float first=(lower-b)*inverse, last=(upper-b)*inverse;
    if (a<0) std::swap(first,last);
    left=std::max(left,first); right=std::min(right,last);
    return left<=right;
}
}

template<bool RGB>
void renderer<RGB>::draw_thick_line_pixels(int x0, int y0, int x1, int y1, int wd)
{
    convert_coords(x0,y0); convert_coords(x1,y1);
    thick_stroke s;
    if (!s.init(x0,y0,x1,y1,wd,width,height)) return;
    // Walk the major axis, visiting only the stroke's narrow band, rather
    // than testing every pixel in a diagonal line's large bounding box.
    if (fabsf(s.ux)>=fabsf(s.uy)) {
        const float slope=s.uy/s.ux, half_span=s.radius/fabsf(s.ux);
        for (int x=s.left;x<=s.right;++x) {
            const float center=s.y+(x-s.x)*slope;
            const float first=std::max(0.0f,center-half_span), last=std::min(float(height-1),center+half_span);
            if (first>last) continue;
            const int start=int(ceilf(first)), end=int(floorf(last));
            float across=s.nx*(x-s.x)+s.ny*(start-s.y);
            float along=s.ux*(x-s.x)+s.uy*(start-s.y);
            for (int y=start;y<=end;++y) {
                const uint8_t c=s.coverage(across,along);
                if (c) putpixel(x,y,c);
                across+=s.ny; along+=s.uy;
            }
        }
    } else {
        const float slope=s.ux/s.uy, half_span=s.radius/fabsf(s.uy);
        for (int y=s.top;y<=s.bottom;++y) {
            const float center=s.x+(y-s.y)*slope;
            const float first=std::max(0.0f,center-half_span), last=std::min(float(width-1),center+half_span);
            if (first>last) continue;
            const int start=int(ceilf(first)), end=int(floorf(last));
            float across=s.nx*(start-s.x)+s.ny*(y-s.y);
            float along=s.ux*(start-s.x)+s.uy*(y-s.y);
            for (int x=start;x<=end;++x) {
                const uint8_t c=s.coverage(across,along);
                if (c) putpixel(x,y,c);
                across+=s.nx; along+=s.ux;
            }
        }
    }
}

template<bool RGB>
void renderer<RGB>::draw_thick_line_scanlines(int x0, int y0, int x1, int y1, int wd)
{
    convert_coords(x0,y0); convert_coords(x1,y1);
    thick_stroke s;
    if (!s.init(x0,y0,x1,y1,wd,width,height)) return;
    const float inverse_n=s.nx ? 1/s.nx : 0, inverse_u=s.ux ? 1/s.ux : 0;
    const uint8_t solid=palette[color][GRAYS-1];
    for (int y=s.top;y<=s.bottom;++y) {
        const float n=s.ny*(y-s.y)-s.nx*s.x, u=s.uy*(y-s.y)-s.ux*s.x;
        float left=0, right=width-1;
        if (!stroke_interval(s.nx,inverse_n,n,-s.radius,s.radius,left,right) ||
            !stroke_interval(s.ux,inverse_u,u,-1,s.length+1,left,right)) continue;
        const int first=int(ceilf(left)), last=int(floorf(right));
        if (first>last) continue;
        // The fully covered interior uses the existing packed framebuffer
        // scanline writer. Only the antialiased fringe needs individual pixels.
        float inner_left=left, inner_right=right;
        const bool full=stroke_interval(s.nx,inverse_n,n,1-s.radius,s.radius-1,inner_left,inner_right) &&
            stroke_interval(s.ux,inverse_u,u,0,s.length,inner_left,inner_right);
        const int full_first=full ? int(ceilf(inner_left)) : last+1;
        const int full_last=full ? int(floorf(inner_right)) : first-1;
        auto fringe=[&](int from,int to) {
            float across=s.nx*(from-s.x)+s.ny*(y-s.y);
            float along=s.ux*(from-s.x)+s.uy*(y-s.y);
            for (int x=from;x<=to;++x) {
                const uint8_t c=s.coverage(across,along);
                if (c) putpixel(x,y,c);
                across+=s.nx; along+=s.ux;
            }
        };
        if (full_first<=full_last) {
            fringe(first,full_first-1);
            draw_scanline(full_first,y,solid,full_last-full_first+1);
            fringe(full_last+1,last);
        } else fringe(first,last);
    }
}

template<bool RGB>
template<int Method>
void renderer<RGB>::draw_thick_line(int x0, int y0, int x1, int y1, int wd)
{
    static_assert(Method>=0 && Method<=2,"MFD_THICK_LINE_METHOD must be 0, 1 or 2");
    if constexpr (Method==0) draw_thick_line_pixels(x0,y0,x1,y1,wd);
    else if constexpr (Method==1) {
    int ex = x1-x0, ey = y1-y0;
    int d = sqrtf((float)(ex*ex + ey*ey));
    if(d == 0)
        return;

    ex = ex*wd/d/2;
    ey = ey*wd/d/2;

    int ax = x0+ey, ay = y0-ex;
    int bx = x0-ey, by = y0+ex;
    int cx = x1+ey, cy = y1-ex;
    int dx = x1-ey, dy = y1+ex;
    draw_triangle(ax, ay, bx, by, cx, cy);
    draw_triangle(bx, by, dx, dy, cx, cy);
    } else draw_thick_line_scanlines(x0,y0,x1,y1,wd);
}

template<bool RGB>
void renderer<RGB>::draw_circle_thin(int xm, int ym, int r)
{
   convert_coords(xm, ym);
                       /* draw a black anti-aliased circle on white background */
   int x = -r, y = 0;           /* II. quadrant from bottom left to top right */
   int i, x2, e2, err = 2-2*r;                             /* error of 1.step */
   r = 1-err;
   do {
       i = (GRAYS-1)*abs(err-2*(x+y)-2)/r;               /* get blend value of pixel */
       putpixeli(xm-x, ym+y, i);                             /*   I. Quadrant */
       putpixeli(xm-y, ym-x, i);                             /*  II. Quadrant */
       putpixeli(xm+x, ym-y, i);                             /* III. Quadrant */
       putpixeli(xm+y, ym+x, i);                             /*  IV. Quadrant */
      e2 = err; x2 = x;                                    /* remember values */
      if (err+y > 0) {                                              /* x step */
          i = (GRAYS-1)*(err-2*x-1)/r;                              /* outward pixel */
          // Coverage uses GRAYS levels, not the original algorithm's 256.
          // Larger distances have no coverage; 7-i would wrap to 255 etc.
          if (i < GRAYS) {
              putpixeli(xm-x, ym+y+1, i);
              putpixeli(xm-y-1, ym-x, i);
              putpixeli(xm+x, ym-y-1, i);
              putpixeli(xm+y+1, ym+x, i);
         }
         err += ++x*2+1;
      }
      if (e2+x2 <= 0) {                                             /* y step */
          i = (GRAYS-1)*(2*y+3-e2)/r;                                /* inward pixel */
          if (i < GRAYS) {
              putpixeli(xm-x2-1, ym+y, i);
              putpixeli(xm-y, ym-x2-1, i);
              putpixeli(xm+x2+1, ym-y, i);
              putpixeli(xm+y, ym+x2+1, i);
         }
         err += ++y*2+1;
      }
   } while (x < 0);
}

template<bool RGB>
void renderer<RGB>::draw_circle_orig(int xm, int ym, int r, int th)
{
    /* draw anti-aliased ellipse inside rectangle with thick line... could be optimized considerably */
    //r--; // todo: is this correct??
    convert_coords(xm, ym);
    int x0 = xm - r, x1 = xm + r, y0 = ym - r, y1 = ym + r;
    
    int a = abs(x1-x0), b = abs(y1-y0), b1 = b&1;  /* outer diameter */
    int a2 = a-2*th, b2 = b-2*th;                            /* inner diameter */
    int dx = 4*(a-1)*b*b, dy = 4*(b1-1)*a*a;                /* error increment */
    float i = a+b2, err = b1*a*a, dx2, dy2, e2;
    float ed; 
                                                     /* thick line correction */
    if (th < 1.5) return draw_circle_thin(xm, ym, r);
    if ((th-1)*(2*b-th) > a*a) b2 = sqrtf(a*(b-a)*i*a2)/(a-th);       
    if ((th-1)*(2*a-th) > b*b) { a2 = sqrtf(b*(a-b)*i*b2)/(b-th); th = (a-a2)/2; }
    if (a == 0 || b == 0) return draw_line(x0,y0, x1,y1);
    if (x0 > x1) { x0 = x1; x1 += a; }        /* if called with swapped points */
    if (y0 > y1) y0 = y1;                                  /* .. exchange them */
    if (b2 <= 0) th = a;                                     /* filled ellipse */
    e2 = 0/*th-floorf(th)*/; th = x0+th-e2;
    dx2 = 4*(a2+2*e2-1)*b2*b2; dy2 = 4*(b1-1)*a2*a2; e2 = dx2*e2;
    y0 += (b+1)>>1; y1 = y0-b1;                              /* starting pixel */
    a = 8*a*a; b1 = 8*b*b; a2 = 8*a2*a2; b2 = 8*b2*b2;
   
    do {
        for (;;) {                           
            if (err < 0 || x0 > x1) { i = x0; break; }
            i = MIN(dx,dy); ed = MAX(dx,dy);
            if (y0 == y1+1 && 2*err > dx && a > b1) ed = a/4;           /* x-tip */
            else ed += 2*ed*i*i/(4*ed*ed+i*i+1)+1;/* approx ed=sqrt(dx*dx+dy*dy) */
            i = (GRAYS-1)*err/ed;                             /* outside anti-aliasing */
            putpixeli(x0,y0, i); putpixeli(x0,y1, i);
            putpixeli(x1,y0, i); putpixeli(x1,y1, i);
            if (err+dy+a < dx) { i = x0+1; break; }
            x0++; x1--; err -= dx; dx -= b1;                /* x error increment */
      }
      for (; i < th && 2*i <= x0+x1; i++) {                /* fill line pixel */
          putpixeli(i,y0,0); putpixeli(x0+x1-i,y0,0); 
          putpixeli(i,y1,0); putpixeli(x0+x1-i,y1,0);
      }    
      while (e2 > 0 && x0+x1 >= 2*th) {               /* inside anti-aliasing */
         i = MIN(dx2,dy2); ed = MAX(dx2,dy2);
         if (y0 == y1+1 && 2*e2 > dx2 && a2 > b2) ed = a2/4;         /* x-tip */
         else  ed += 2*ed*i*i/(4*ed*ed+i*i);                 /* approximation */
         i = (GRAYS-1)-(GRAYS-1)*e2/ed;             /* get intensity value by pixel error */
         putpixeli(th,y0, i); putpixeli(x0+x1-th,y0, i);
         putpixeli(th,y1, i); putpixeli(x0+x1-th,y1, i);
         if (e2+dy2+a2 < dx2) break; 
         th++; e2 -= dx2; dx2 -= b2;                     /* x error increment */
      }
      e2 += dy2 += a2;
      y0++; y1--; err += dy += a;                                   /* y step */
   } while (x0 < x1);
   
   if (y0-y1 <= b)             
   {
      if (err > dy+a) { y0--; y1++; err -= dy -= a; }
      for (; y0-y1 <= b; err += dy += a) { /* too early stop of flat ellipses */
         i = (GRAYS-1)*4*err/b1;           /* -> finish tip of ellipse */
         putpixeli(x0,y0, i); putpixeli(x1,y0++, i);
         putpixeli(x0,y1, i); putpixeli(x1,y1--, i);
      }
   }
}

uint8_t *sp_malloc(int size)
{
#if defined(__linux__) || defined(CONFIG_IDF_TARGET_ESP32)
    return (uint8_t*)malloc(size);
#else
    return (uint8_t*)heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
#endif    
}

struct circle_cache_t
{
    circle_cache_t(int size, uint8_t *d) : sz(size) {
        gettimeofday(&tv, 0);
        enc = sp_malloc(sz);
        memcpy(enc, d, sz);
    }

    uint8_t *get_data() {
        gettimeofday(&tv, 0);
        return enc;
    }

    int age() {
        timeval tv2;
        gettimeofday(&tv2, 0);
        return 1000000*(tv2.tv_sec - tv.tv_sec) + (tv2.tv_usec - tv.tv_usec);
    }
        
    struct timeval tv;
    int sz;
    uint8_t *enc;
};

static std::map <std::pair <int, int>, circle_cache_t > circle_cache;
static void putpixelb(uint8_t *buf, int r, int x, int y, uint8_t c)
{
    if(x<0 || y < 0 || x> 2*r || y > r)
        return;
    int d = 7-c;
    if(d<0) d = 0;
    if(d>7) d = 7; // should not normally get hit
    buf[(2*r+1)*y+x] = d;
}

template<bool RGB>
void renderer<RGB>::draw_circle(int xm, int ym, int r, int th)
{
    //printf("draw circle %d %d %d %d\n", xm, ym, r, th);
//    draw_circle_orig(xm, ym, r, th);
//    return;
    
    if (th < 1.5) return draw_circle_thin(xm, ym, r);
    // The cached path below operates on byte-per-pixel RGB framebuffers.
    if(r < 20 || !RGB) {
        draw_circle_orig(xm, ym, r, th);        
        return;
    }

    std::pair pair = std::make_pair(r, th);
    // render circle from cache
    if(circle_cache.find(pair) != circle_cache.end()) {
        convert_coords(xm, ym);
        circle_cache_t &c = circle_cache.at(pair);
        uint8_t *buf = c.get_data();
        int sz = c.sz;
        int x = 0, y = 0;
        for(int i=0; i<sz; i++) {
            if(buf[i] & 0x80) {
                uint8_t len = (buf[i] & ~0x80) + 1;
                x+=len%(2*r+1);
                y+=len/(2*r+1);
                if(x > 2*r) {
                    x -= 2*r+1;
                    y++;
                }
            } else {
                uint8_t c = buf[i]&0x7;
                uint8_t len = (buf[i]>>3) + 1;

                uint8_t value = palette[color][c];
                int len1 = len, len2=0;
                if(len1 + x > 2*r) {
                    len1 = 2*r+1 - x;
                    len2 = len - len1;
                }

                int idx1 = width*(ym-r+y);
                int idx2 = width*(ym+r-y);
                int lenr = len1;
                int xp = xm - r + x;
                if(xp < 0) {
                    lenr += xp;
                    xp = 0;
                } else {
                    idx1 += xp;
                    idx2 += xp;
                }
                
                if(xp + lenr >= width)
                    lenr = width - 1 - xp;

                if(lenr > 0) {
                    if(c == GRAYS-1) {
                        if(idx1 > 0 && idx1 + lenr < width*height)
                            memset(framebuffer + idx1, value, lenr);
                        if(idx2 > 0 && idx2 + lenr < width*height)
                            memset(framebuffer + idx2, value, lenr);
                    } else {
                        if(idx1 > 0 && idx1 + lenr < width*height)
                            rgb_blend_span(framebuffer+idx1,lenr,palette[color][GRAYS-1],c);
                        if(idx2 > 0 && idx2 + lenr < width*height)
                            rgb_blend_span(framebuffer+idx2,lenr,palette[color][GRAYS-1],c);
                    }
                }
                x+=len1;
                if(x > 2*r) {
                    x -= 2*r+1;
                    y++;
                }
                
                // len2
                if(len2) {
                    idx1 = width*(ym-r+y);
                    idx2 = width*(ym+r-y);

                    int lenr = len2;
                    xp = xm - r + x;
                    if(xp < 0) {
                        lenr += xp;
                        xp = 0;
                    } else {
                        idx1 += xp;
                        idx2 += xp;
                    }
                
                    if(xp + lenr >= width)
                        lenr = width - 1 - xp;

                    if(lenr > 0) {
                        if(c == GRAYS-1) {
                            if(idx1 > 0 && idx1 + lenr < width*height)
                                memset(framebuffer + idx1, value, lenr);
                            if(idx2 > 0 && idx2 + lenr < width*height)
                                memset(framebuffer + idx2, value, lenr);
                        } else {
                            if(idx1 > 0 && idx1 + lenr < width*height)
                                rgb_blend_span(framebuffer+idx1,lenr,palette[color][GRAYS-1],c);
                            if(idx2 > 0 && idx2 + lenr < width*height)
                                rgb_blend_span(framebuffer+idx2,lenr,palette[color][GRAYS-1],c);
                        }
                    }
                    x+=len2;
                }
            }
        }
        return;
    }

    // render to buffer 1/2 circle into cache
    uint8_t *buf = sp_malloc(2*(r+1)*(r+1));
    memset(buf, 0, 2*(r+1)*(r+1));
    /* draw anti-aliased ellipse inside rectangle with thick line... could be optimized considerably */
    int x0 = 0, x1 = 2*r, y0 = 0, y1 = 2*r;
    
    int a = abs(x1-x0), b = abs(y1-y0), b1 = b&1;  /* outer diameter */
    int a2 = a-2*th, b2 = b-2*th;                            /* inner diameter */
    int dx = 4*(a-1)*b*b, dy = 4*(b1-1)*a*a;                /* error increment */
    float i = a+b2, err = b1*a*a, dx2, dy2, e2;
    float ed;
    int oth = th;
                                                     /* thick line correction */
    if ((th-1)*(2*b-th) > a*a) b2 = sqrtf(a*(b-a)*i*a2)/(a-th);       
    if ((th-1)*(2*a-th) > b*b) { a2 = sqrtf(b*(a-b)*i*b2)/(b-th); th = (a-a2)/2; }
//    if (a == 0 || b == 0) return draw_line(x0,y0, x1,y1);
    if (x0 > x1) { x0 = x1; x1 += a; }        /* if called with swapped points */
    if (y0 > y1) y0 = y1;                                  /* .. exchange them */
    if (b2 <= 0) th = a;                                     /* filled ellipse */
    e2 = 0/*th-floorf(th)*/; th = x0+th-e2;
    dx2 = 4*(a2+2*e2-1)*b2*b2; dy2 = 4*(b1-1)*a2*a2; e2 = dx2*e2;
    y0 += (b+1)>>1; y1 = y0-b1;                              /* starting pixel */
    a = 8*a*a; b1 = 8*b*b; a2 = 8*a2*a2; b2 = 8*b2*b2;
   
    do {
        for (;;) {                           
            if (err < 0 || x0 > x1) { i = x0; break; }
            i = MIN(dx,dy); ed = MAX(dx,dy);
            if (y0 == y1+1 && 2*err > dx && a > b1) ed = a/4;           /* x-tip */
            else ed += 2*ed*i*i/(4*ed*ed+i*i+1)+1;/* approx ed=sqrt(dx*dx+dy*dy) */
            i = (GRAYS-1)*err/ed;                             /* outside anti-aliasing */
            //putpixelb(buf, r, x0,y0, i);
            putpixelb(buf, r, x0,y1, i);
            //putpixelb(buf, r, x1,y0, i);
            putpixelb(buf, r, x1,y1, i);
            if (err+dy+a < dx) { i = x0+1; break; }
            x0++; x1--; err -= dx; dx -= b1;                /* x error increment */
      }
      for (; i < th && 2*i <= x0+x1; i++) {                /* fill line pixel */
          //putpixelb(buf, r, i,y0,0); putpixelb(buf, r, x0+x1-i,y0,0); 
          putpixelb(buf, r, i,y1,0); putpixelb(buf, r, x0+x1-i,y1,0);
      }    
      while (e2 > 0 && x0+x1 >= 2*th) {               /* inside anti-aliasing */
         i = MIN(dx2,dy2); ed = MAX(dx2,dy2);
         if (y0 == y1+1 && 2*e2 > dx2 && a2 > b2) ed = a2/4;         /* x-tip */
         else  ed += 2*ed*i*i/(4*ed*ed+i*i);                 /* approximation */
         i = (GRAYS-1)-(GRAYS-1)*e2/ed;             /* get intensity value by pixel error */
         //putpixelb(buf, r, th,y0, i); putpixelb(buf, r, x0+x1-th,y0, i);
         putpixelb(buf, r, th,y1, i); putpixelb(buf, r, x0+x1-th,y1, i);
         if (e2+dy2+a2 < dx2) break; 
         th++; e2 -= dx2; dx2 -= b2;                     /* x error increment */
      }
      e2 += dy2 += a2;
      y0++; y1--; err += dy += a;                                   /* y step */
   } while (x0 < x1);

#if 0 // seems to be not needed
   if (y0-y1 <= b)             
   {
      if (err > dy+a) { y0--; y1++; err -= dy -= a; }
      for (; y0-y1 <= b; err += dy += a) { /* too early stop of flat ellipses */
         i = (GRAYS-1)*4*err/b1;           /* -> finish tip of ellipse */
         putpixelb(buf, r, x0,y0, i); putpixelb(buf, r, x1,y0++, i);
         putpixelb(buf, r, x0,y1, i); putpixelb(buf, r, x1,y1--, i);
      }
   }
#endif

   // now encode the buffer with runlength compression
   uint8_t *rbuf = sp_malloc(2*r*(r+1));
   int cnt = 1, cur = buf[0], sz=0;
   for(int i=1; i<2*(r+1)*(r+1); i++) {
       if(cur && (cur != buf[i] || cnt==16)) {
           // encode up to 16 runs for c>0
           rbuf[sz++] = cur | ((cnt-1)<<3);
           cur = buf[i];
           cnt = 1;
       } else if(!cur && (cur != buf[i] || cnt == 128)) {
           // encode up to 128 runs for c == 0
           rbuf[sz++] = 0x80 | (cnt-1);
           cur = buf[i];
           cnt = 1;
       } else
           cnt++;
   }
   free(buf);
   circle_cache.emplace(pair, circle_cache_t(sz, rbuf));
   free(rbuf);

   // free obsolete circles from cache
   std::list <std::map <std::pair <int, int>, circle_cache_t >::iterator> obsolete;
   for(std::map <std::pair <int, int>, circle_cache_t >::iterator it = circle_cache.begin(); it!=circle_cache.end(); it++) {
       if(it->second.age() > 1000000)
           obsolete.push_back(it);
   }

   for(std::list <std::map <std::pair <int, int>, circle_cache_t >::iterator>::iterator it = obsolete.begin(); it != obsolete.end(); it++) {
       free((*it)->second.enc);
       circle_cache.erase(*it);
   }

   // now draw it using the cache we just made
   draw_circle(xm, ym, r, oth);
}

// rasterize a flat triangle
template<bool RGB>
void renderer<RGB>::draw_flat_tri(int x1, int y1, int x2, int x3, int y2)
{
    if (x2 > x3) {
        int tx = x3;
        x3 = x2;
        x2 = tx;
    }

    float inv = 1.0f / (y2-y1);
    float invslope1 = (x2 - x1)*inv;
    float invslope2 = (x3 - x1)*inv;

    int ys;
    if(y1 < y2) {
        ys = 1;
    } else {
        ys = -1;
        invslope1 = -invslope1;
        invslope2 = -invslope2;
    }

    draw_line(x1, y1, x2, y2, false);
    draw_line(x1, y1, x3, y2, false);

    float curx2 = x1;
    float curx3 = x1;

    int y = y1;
    uint8_t value = palette[color][GRAYS-1];
    
    for (;;) {
        // Left edge antialiasing
        int icurx2 = curx2;
        int icurx3 = curx3;

#if 0 // works in all cases, slower with antialiasing
        for (int x = icurx2+1;x <= icurx3; x++)
            putpixel(x, y, (GRAYS-1));
#else
        // fill scanline, no antialiasing??
        draw_scanline(icurx2+1, y, value, icurx3-icurx2);
#endif
        if(y == y2)
            break;
        y+=ys;

        curx2 += invslope1;
        curx3 += invslope2;
    }
}

// draw a triangle with the verticies in order from top to bottom
template<bool RGB>
void renderer<RGB>::draw_tri(int x1, int y1, int x2, int y2, int x3, int y3)
{
    if (y2 == y3)
        draw_flat_tri(x1, y1, x2, x3, y2);
    /* check for trivial case of top-flat triangle */
    else if (y1 == y2)
        draw_flat_tri(x3, y3, x1, x2, y1);
    else {
        /* general case - split the triangle in a topflat and bottom-flat one */
        int x4 = x1 + (float)(y2-y1) / (float)(y3-y1) * (x3 - x1);
        draw_flat_tri(x1, y1, x2, x4, y2);
        draw_flat_tri(x3, y3, x2, x4, y2);
    }
}

template<bool RGB>
void renderer<RGB>::draw_triangle(int x1, int y1, int x2, int y2, int x3, int y3)
{
    convert_coords(x1, y1);
    convert_coords(x2, y2);
    convert_coords(x3, y3);
#if 0
    if(x1 < 0 || x2 < 0 || x3 < 0 ||
       x1 > width || x2 > width || x3 > width ||
       y1 < 0 || y2 < 0 || y3 < 0 ||
       y1 > height || y2 > height || y3 > height) {
        printf("triangle out of screen\n");
        return;
    }
#endif
    // reorder coordinates so x1, y1 at top, and x2 to left
    if(y1 <= y2 && y1 <= y3) {
        if(y2 <= y3)
            draw_tri(x1, y1, x2, y2, x3, y3);
        else
            draw_tri(x1, y1, x3, y3, x2, y2);
    } else if(y2 <= y1 && y2 <= y3) {
        if(y1 <= y3)
            draw_tri(x2, y2, x1, y1, x3, y3);
        else
            draw_tri(x2, y2, x3, y3, x1, y1);
    } else {
        if(y1 <= y2)
            draw_tri(x3, y3, x1, y1, x2, y2);
        else
            draw_tri(x3, y3, x2, y2, x1, y1);
    }
}

template<bool RGB>
void renderer<RGB>::draw_box(int x0, int y0, int w, int h, bool invert)
{
    if(w<=0 || h<=0)return;
    switch(rotation) {
    case 3: {
        int t = x0;
        x0 = y0;
        y0 = height - t - w;
        t = w, w = h, h = t;
    } break;
    case 2: // rotate 180
        x0 = width - x0 - w;
        y0 = height - y0 - h;
        break;
    case 1: {
        int t = x0;
        x0 = width - y0 - h;
        y0 = t;
        t = w, w = h, h = t;
    } break;
    default: // no conversion
        break;
    }

    if(x0 < 0 || y0 < 0 || (x0+w) > width || (y0+h) > height) {
        printf("draw box out of range %d %d %d %d\n", x0, y0, w, h);
        return;
    }

    if(invert) {
        for(int y = y0; y<y0+h; y++)
            invert_scanline(x0, y, w);
    } else {
        if constexpr (!RGB) {
            if(color==DISPLAY_BACKGROUND_COLOR) {
                for(int y=y0;y<y0+h;++y)jlx_clear_scanline(x0,y,w);
                return;
            }
        }
        uint8_t value = palette[color][GRAYS-1];
        for(int y = y0; y<y0+h; y++)
            draw_scanline(x0, y, value, w);
    }
}

static int cur_font = 0;
int draw_min_font_height() { return fonts[0].h; }
bool draw_set_font(int &ht)
{
    for(int i=FONT_COUNT-1; i >= 0; i--) {
        if(ht >= fonts[i].h) {
            cur_font = i;
            ht = fonts[i].h;
            return true;
        }
    }

    return false;
}

bool draw_set_font(int &ht, const std::string &text)
{
    for (int i=FONT_COUNT-1; i>=0; --i) {
        if (ht < fonts[i].h) continue;
        bool complete=true;
        for (unsigned char c : text) {
            if (c < FONT_MIN || c > FONT_MAX) continue;
            const int index=c-FONT_MIN;
            // Ignore characters absent even from the full small font, just
            // as draw_text does. A missing glyph in a numeric-only font must
            // not make an otherwise drawable word appear to fit at zero width.
            if (!fonts[i].font_data[index].w && fonts[0].font_data[index].w) {
                complete=false;
                break;
            }
        }
        if (!complete) continue;
        cur_font=i;
        ht=fonts[i].h;
        return true;
    }
    return false;
}

struct rglyph_t {
    rglyph_t(int size, uint8_t *buf) : sz(size) {
        data = sp_malloc(size);
        if(data) memcpy(data, buf, size);
    }
    rglyph_t(const rglyph_t &) = delete;
    rglyph_t &operator=(const rglyph_t &) = delete;
    rglyph_t(rglyph_t &&other) noexcept : data(other.data), sz(other.sz) { other.data = nullptr; }
    ~rglyph_t() { free(data); }
    uint8_t *data;
    int sz;
};

static std::map<std::pair<int, char>, rglyph_t> r_glyphs;
static void clear_glyph_cache() { r_glyphs.clear(); }
#ifdef MFD_THICK_LINE_BENCHMARK
void draw_reset_glyph_cache() { clear_glyph_cache(); }
#endif
// Shared cold-path preparation. The integer renderer's scanline loop and
// warm-cache lookup sequence are unchanged; fractional drawing reuses this
// same rotated RLE data instead of maintaining another glyph cache.
static int encode_glyph_rle(const uint8_t *buf,int area,uint8_t *rbuf)
{
    int count=1,last=buf[0],size=0;
    for(int i=1;i<=area;++i) {
        if(i==area || buf[i]!=last || count==4096) {
            if(count<=16)rbuf[size++]=last|((count-1)<<3);
            else {rbuf[size++]=last|((count&15)<<3)|128;rbuf[size++]=(count>>4)-1;}
            if(i<area)last=buf[i];
            count=1;
        } else ++count;
    }
    return size;
}
static bool prepare_glyph(const std::pair<int,char> &pair,const character &ch,int w,int h)
{
    const int area=w*h;
    uint8_t *buf=sp_malloc(area);
    if(!buf)return false;
    uint8_t *source=rotation?sp_malloc(area):buf;
    if(!source || !font_render_glyph(pair.first,pair.second,source,area)) {
        if(source!=buf)free(source);
        free(buf);return false;
    }
    switch(rotation) {
    case 1:
        for(int y=0;y<ch.h;++y)for(int x=0;x<ch.w;++x)buf[x*w+w-1-y]=source[y*ch.w+x];
        break;
    case 2:
        for(int i=0;i<area;++i)buf[area-1-i]=source[i];
        break;
    case 3:
        for(int y=0;y<ch.h;++y)for(int x=0;x<ch.w;++x)buf[(h-1-x)*w+y]=source[y*ch.w+x];
        break;
    default:
        if(source!=buf)memcpy(buf,source,area);
        break;
    }
    if(source!=buf)free(source);
    uint8_t *rbuf=sp_malloc(area);
    if(!rbuf){free(buf);return false;}
    const int size=encode_glyph_rle(buf,area,rbuf);
    free(buf);
    rglyph_t glyph(size,rbuf);free(rbuf);
    if(!glyph.data)return false;
    r_glyphs.emplace(pair,std::move(glyph));
    return true;
}

// Choose clipping once per glyph. Normal text keeps the original scanline loop.
template<bool RGB> template<bool Clip>
void renderer<RGB>::render_glyph_runs(const uint8_t *data, int sz, int x, int y, int w)
{
    // we have rotated buffer data;
//    y+=ch.yoff;
    int i=0;
    int xc = 0;
    while(i<sz) {
        int v = data[i++];
        int g = v&(GRAYS-1), cnt;
        if(v & 0x80) // extended
            cnt = (data[i++]+1)*16 + ((v&0x78)>>3);
        else
            cnt = (v>>3)+1;

        uint8_t value = palette[color][g];
#if 0 // unoptimized (better blending)
        // TODO make faster rendering work?
        for(int j=0; j<cnt; j++) {
            putpixel(x+xc, y, g);
            if(++xc >= w) {
                xc = 0;
                y++;
            }
        }
#else
        if(g) {
            for(int j=0; j<cnt;) {
                int len = MIN(cnt-j, w-xc);
                if(static_cast<unsigned>(y) < height) {
                    if constexpr (Clip) {
                        int first = std::max(0, x+xc), last = std::min(width, x+xc+len);
                        if (last > first) draw_scanline(first, y, value, last-first);
                    } else draw_scanline(x+xc, y, value, len);
                }
                xc += len;
                j += len;
                if(xc == w) {
                    xc = 0;
                    y++;
                }
            }
        } else {
            y += cnt/w;
            xc += cnt%w;
            if(xc >= w) {
                xc-=w;
                y++;
            }
        }
#endif
    }
}

template<bool RGB>
int renderer<RGB>::render_glyph(char c, int x, int y)
{
    if(c < FONT_MIN || c > FONT_MAX)
        return 0;
    
    const character &ch = fonts[cur_font].font_data[c-FONT_MIN];

    if (!ch.w || !ch.h) return ch.w;
    int w = ch.w, h = ch.h;
    if(rotation == 1 || rotation == 3) {
        int t = w;
        w = h;
        h = t;
    }

    // convert to correct corner of glyph
    switch(rotation) {
    case 3:
        y -= h-1;
        break;
    case 2:
        x -= w-1;
        y -= h-1;
        break;
    case 1:
        x -= w-1;
        break;
    case 0:
        // no conversion
        break;
    }
    if (x+w <= 0 || x >= width || y+h <= 0 || y >= height) return ch.w;

    std::pair pair = std::make_pair(cur_font, c);
    if(r_glyphs.find(pair) == r_glyphs.end()) {
        if(!prepare_glyph(pair,ch,w,h))return ch.w;
    }

    rglyph_t &rg = r_glyphs.at(pair);
    if (x < 0 || x+w > width) render_glyph_runs<true>(rg.data,rg.sz,x,y,w);
    else render_glyph_runs<false>(rg.data,rg.sz,x,y,w);
    return ch.w;
}

int draw_text_width(const std::string &str)
{
    int w = 0;
    for(int i=0; i<str.length(); i++) {
        char c = str[i];
        if(c < FONT_MIN || c > FONT_MAX)
            continue; // Unsupported bytes are skipped by render_glyph too.
        w += fonts[cur_font].font_data[c-FONT_MIN].w;
    }
    return w;
}

int draw_text_height(const std::string &str)
{
    int height = 0;
    for (unsigned char c : str)
        if (c >= FONT_MIN && c <= FONT_MAX)
            height = std::max(height, int(fonts[cur_font].font_data[c-FONT_MIN].h));
    return height;
}

template<bool RGB>
void renderer<RGB>::draw_text(int x, int y, const std::string &str)
{
    //printf("draw text %d %d %s\n", x, y, str.c_str());
    convert_coords(x, y);
    for(int i=0; i<str.length(); i++) {
        switch(rotation) {
        case 3:
            y -= render_glyph(str[i], x, y);
            break;
        case 2: // rotate 180
            x -= render_glyph(str[i], x, y);
            break;
        case 1:
            y += render_glyph(str[i], x, y);
            break;
        default: // no conversion
            x += render_glyph(str[i], x, y);
            break;
        }
    }
}

#include "draw_text_fixed.h"

void draw_color(color_e c)
{
    color = c;
}

void draw_line(int x0, int y0, int x1, int y1, bool convert)
{
    if (hardware_is_rgb()) renderer<true>::draw_line(x0, y0, x1, y1, convert);
    else renderer<false>::draw_line(x0, y0, x1, y1, convert);
}

template<bool RGB>
void renderer<RGB>::draw_line_shaded(int x0,int y0,int x1,int y1,uint8_t shade)
{
    if(!shade)return;
    convert_coords(x0,y0);convert_coords(x1,y1);
    if(x1<x0 || (x1==x0 && y1<y0)){std::swap(x0,x1);std::swap(y0,y1);}
    const int value=palette[color][std::min(unsigned(shade),unsigned(GRAYS-1))];
    const int dx=abs(x1-x0),dy=abs(y1-y0),sx=x0<x1?1:-1,sy=y0<y1?1:-1;
    int error=dx-dy,row=y0,first=x0,previous=x0;
    auto flush=[&](){draw_scanline(std::min(first,previous),row,value,abs(previous-first)+1);};
    for(;;) {
        if(y0!=row){flush();row=y0;first=x0;}
        previous=x0;
        if(x0==x1 && y0==y1)break;
        const int twice=2*error;
        if(twice>-dy){error-=dy;x0+=sx;}
        if(twice<dx){error+=dx;y0+=sy;}
    }
    flush();
}
void draw_line_shaded(int x0,int y0,int x1,int y1,uint8_t shade)
{
    if(hardware_is_rgb())renderer<true>::draw_line_shaded(x0,y0,x1,y1,shade);
    else renderer<false>::draw_line_shaded(x0,y0,x1,y1,shade);
}

void draw_thick_line(int x0, int y0, int x1, int y1, int wd)
{
    if (hardware_is_rgb()) renderer<true>::draw_thick_line(x0, y0, x1, y1, wd);
    else renderer<false>::draw_thick_line(x0, y0, x1, y1, wd);
}

#ifdef MFD_THICK_LINE_BENCHMARK
template<bool RGB>
static thick_line_function thick_line_implementation(thick_line_method method)
{
    switch (method) {
    case thick_line_method::pixels: return renderer<RGB>::template draw_thick_line<0>;
    case thick_line_method::triangles: return renderer<RGB>::template draw_thick_line<1>;
    case thick_line_method::scanlines: return renderer<RGB>::template draw_thick_line<2>;
    }
    return nullptr;
}
thick_line_function draw_thick_line_implementation(thick_line_method method)
{
    return hardware_is_rgb() ? thick_line_implementation<true>(method) : thick_line_implementation<false>(method);
}
#endif

void draw_circle(int xm, int ym, int r, int th)
{
    if (hardware_is_rgb()) renderer<true>::draw_circle(xm, ym, r, th);
    else renderer<false>::draw_circle(xm, ym, r, th);
}

void draw_triangle(int x1, int y1, int x2, int y2, int x3, int y3)
{
    if (hardware_is_rgb()) renderer<true>::draw_triangle(x1, y1, x2, y2, x3, y3);
    else renderer<false>::draw_triangle(x1, y1, x2, y2, x3, y3);
}

void draw_box(int x, int y, int w, int h, bool invert)
{
    if (hardware_is_rgb()) renderer<true>::draw_box(x, y, w, h, invert);
    else renderer<false>::draw_box(x, y, w, h, invert);
}

void draw_text(int x, int y, const std::string &str)
{
    if (hardware_is_rgb()) renderer<true>::draw_text(x, y, str);
    else renderer<false>::draw_text(x, y, str);
}
