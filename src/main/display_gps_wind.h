/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#pragma once
#include <array>
#include "current_vector.h"

// Included by display.cpp after square_display. The native and JSON pages
// construct this same widget; its drawing bounds always remain square.
struct gps_wind_display : public square_display {
    gps_wind_display() : square_display(TRUE_HEADING) {}

    struct point { float x,y; };
    void fit() override {
        square_display::fit();
        r=(side/2)*4/5;
        xc=draw_x+side/2;yc=draw_y+side/2;
        outer_radius=lroundf(r*1.08f);outer_thickness=std::max(2,r/12);
        inner_radius=lroundf(r*.91f);inner_thickness=std::max(7,r/7);
    }
    point polar(float across,float outward,float s,float c) const {
        return {xc+r*(across*c+outward*s),yc+r*(across*s-outward*c)};
    }
    static const std::array<point,36> &directions() {
        // Fixed angular steps need their trigonometry only once. Rotate these
        // vectors by heading each frame instead of evaluating sin/cos per tick.
        static const auto result=[] {
            std::array<point,36> a{};
            for(int i=0;i<36;++i) {
                float angle=deg2rad(i*10);
                a[i]={sinf(angle),cosf(angle)};
            }
            return a;
        }();
        return result;
    }
    void band(int radius,int thickness,int outline_pad=0) {
        draw_color(PANEL_COLOR);
        if(hardware_is_rgb())draw_circle(xc,yc,radius,thickness);
        else {
            // Mono has no dark-colour palette: outline the band so its white
            // ticks and numerals remain visible. Extra outline clearance does
            // not change the text's size, radius or rotation.
            draw_circle(xc,yc,radius+outline_pad);
            draw_circle(xc,yc,radius-thickness-outline_pad);
        }
    }
    void radial_tick(float s,float c,float outer,float inner) {
        draw_line_fp(xc+outer*s,yc-outer*c,xc+inner*s,yc-inner*c);
    }
    void compass_number(int bearing,float s,float c,float height) {
        // Small continuous stroke digits, not rotated font bitmaps. Coordinates
        // are a 4 by 6 grid; 254 lifts the pen and 255 ends a digit.
        constexpr auto p=[](int x,int y){return uint8_t(8*x+y);};
        static constexpr uint8_t digits[10][16]={
            {p(1,0),p(3,0),p(4,1),p(4,5),p(3,6),p(1,6),p(0,5),p(0,1),p(1,0),255},
            {p(1,1),p(2,0),p(2,6),254,p(0,6),p(4,6),255},
            {p(0,1),p(1,0),p(3,0),p(4,1),p(4,2),p(0,6),p(4,6),255},
            {p(0,0),p(4,0),p(2,3),p(3,3),p(4,4),p(4,5),p(3,6),p(0,6),255},
            {p(3,6),p(3,0),p(0,4),p(4,4),255},
            {p(4,0),p(0,0),p(0,3),p(3,3),p(4,4),p(4,5),p(3,6),p(0,6),255},
            {p(4,0),p(1,0),p(0,2),p(0,5),p(1,6),p(3,6),p(4,5),p(4,4),p(3,3),p(0,3),255},
            {p(0,0),p(4,0),p(1,6),255},
            {p(1,0),p(3,0),p(4,1),p(4,2),p(0,4),p(0,5),p(1,6),p(3,6),p(4,5),p(4,4),p(0,2),p(0,1),p(1,0),255},
            {p(4,3),p(1,3),p(0,2),p(0,1),p(1,0),p(3,0),p(4,1),p(4,4),p(3,6),p(0,6),255}
        };
        const float unit=height/6, radius=inner_radius-inner_thickness*.55f;
        const float center_x=xc+radius*s,center_y=yc-radius*c;
        const int number[]={bearing/100,(bearing/10)%10,bearing%10};
        for(int i=0;i<3;++i) {
            point previous{};bool have=false;
            for(uint8_t code:digits[number[i]]) {
                if(code==255)break;
                if(code==254){have=false;continue;}
                const float x=(i*6+code/8-8)*unit,y=(int(code%8)-3)*unit;
                const point next{center_x+x*c-y*s,center_y+x*s+y*c};
                if(have) {
                    if(hardware_is_rgb()) {
                        // Two parallel fractional strokes give RGB digits more
                        // weight without rounding their rotating endpoints.
                        const float dx=next.x-previous.x,dy=next.y-previous.y;
                        const float scale=std::max(.5f,height/36)/sqrtf(dx*dx+dy*dy);
                        const float nx=-dy*scale,ny=dx*scale;
                        draw_line_fp(previous.x+nx,previous.y+ny,next.x+nx,next.y+ny);
                        draw_line_fp(previous.x-nx,previous.y-ny,next.x-nx,next.y-ny);
                    } else draw_line_fp(previous.x,previous.y,next.x,next.y);
                }
                previous=next;have=true;
            }
        }
    }
    void render_rings(float heading) {
        band(outer_radius,outer_thickness);
        band(inner_radius,inner_thickness,1);
        const auto &angles=directions();
        for(int i=0;i<36;++i) {
            const auto a=angles[i];
            draw_color(i>0 && i<=6?GAUGE_RING_COLOR:i>=30?GAUGE_DIAL_COLOR:COMPASS_TEXT_COLOR);
            radial_tick(a.x,a.y,outer_radius-1,
                        outer_radius-outer_thickness*(i%3?.40f:.85f));
        }
        if(!std::isfinite(heading))return;
        const float angle=deg2rad(heading),sh=sinf(angle),ch=cosf(angle);
        const float number_height=std::max(6.f,inner_thickness*.68f);
        draw_color(COMPASS_TEXT_COLOR);
        for(int i=0;i<36;++i) {
            const float s=angles[i].x*ch-angles[i].y*sh,c=angles[i].y*ch+angles[i].x*sh;
            draw_color(COMPASS_TEXT_COLOR);
            radial_tick(s,c,inner_radius,inner_radius-inner_thickness*(i%3?.16f:.22f));
            if(i%(side<120?6:3)==0){draw_color(COMPASS_TEXT_COLOR);compass_number(i*10,s,c,number_height);}
        }
    }
    void draw_tick(float value,color_e color,char label) {
        if(!std::isfinite(value))return;
        const float angle=deg2rad(value),s=sinf(angle),c=cosf(angle);
        const auto tip=polar(0,.8f,s,c),left=polar(-.18f,1.25f,s,c),right=polar(.18f,1.25f,s,c);
        draw_color(color);
        if(hardware_is_rgb())draw_triangle_fp(tip.x,tip.y,left.x,left.y,right.x,right.y);
        else {
            draw_line_fp(tip.x,tip.y,left.x,left.y);
            draw_line_fp(left.x,left.y,right.x,right.y);
            draw_line_fp(right.x,right.y,tip.x,tip.y);
        }
        draw_color(label=='T'?CURRENT_TEXT_COLOR:APPARENT_WIND_LETTER_COLOR);
        const int thick=std::max(1,int(lroundf(r/45.f)));
        auto stroke=[&](float x0,float y0,float x1,float y1) {
            const auto a=polar(x0,y0,s,c),b=polar(x1,y1,s,c);
            draw_thick_line(lroundf(a.x),lroundf(a.y),lroundf(b.x),lroundf(b.y),thick);
        };
        if(label=='T') {
            stroke(-.065f,1.22f,.065f,1.22f);stroke(0,1.22f,0,1.08f);
        } else {
            stroke(-.05f,1.08f,0,1.22f);stroke(0,1.22f,.05f,1.08f);
            stroke(-.032f,1.13f,.032f,1.13f);
        }
    }
    static std::string bearing_text(float value) {
        return std::isfinite(value)?std::to_string(int(lroundf(resolv(value,180)))%360):"---";
    }
    void corner(const std::string &value,const char *label,bool right,bool bottom) {
        int font=std::max(8,r/3);draw_set_font(font,value);
        const int text_y=bottom?draw_y+side-font:draw_y;
        draw_color(TEXT_COLOR);
        draw_text(right?draw_x+side-draw_text_width(value):draw_x,text_y,value);
        int small=std::max(6,r/7);draw_set_font(small,label);
        const int gap=std::max(1,side/100);
        const int label_y=bottom?text_y-small-gap:draw_y+font+gap;
        draw_color(MUTED_TEXT_COLOR);
        draw_text(right?draw_x+side-draw_text_width(label):draw_x,label_y,label);
    }
    void render_current(float heading,float course) {
        const float leeway=display_data[LEEWAY_ANGLE].value;
        const std::array<float,5> inputs={display_data[GPS_SPEED].value,course,
                                        display_data[WATER_SPEED].value,heading,leeway};
        if(!current_initialized || !std::equal(inputs.begin(),inputs.end(),current_inputs.begin(),
                [](float a,float b){return a==b || (std::isnan(a)&&std::isnan(b));})) {
            current_inputs=inputs;current_initialized=true;
            current=calculate_current(inputs[0],inputs[1],inputs[2],inputs[3],inputs[4]);
        }

        // Fixed, heading-up boat outline supplies the reference for current
        // and leeway; it does not tilt with COG or with sideways water motion.
        static constexpr point hull[]={
            {0,.60f},{-.08f,.45f},{-.16f,.20f},{-.18f,-.12f},{-.16f,-.52f},
            {.16f,-.52f},{.18f,-.12f},{.16f,.20f},{.08f,.45f},{0,.60f}
        };
        draw_color(TEXT_COLOR);
        auto previous=polar(hull[0].x,hull[0].y,0,1);
        for(size_t i=1;i<sizeof(hull)/sizeof(*hull);++i) {
            const auto next=polar(hull[i].x,hull[i].y,0,1);
            draw_line_fp(previous.x,previous.y,next.x,next.y);previous=next;
        }

        point label_center{float(xc),float(yc)};
        if(std::isfinite(current.speed) && current.speed>=.05f) {
            // Size is fixed; the number carries speed. Do not invent a
            // direction for a current that rounds to zero at 0.1 kt resolution.
            const float s=current.starboard/current.speed,c=current.forward/current.speed;
            const auto tip=polar(0,.50f,s,c),left=polar(-.24f,.04f,s,c),right=polar(.24f,.04f,s,c);
            const auto neck_left=polar(-.16f,.04f,s,c),neck_right=polar(.16f,.04f,s,c);
            const auto tail_left=polar(-.16f,-.40f,s,c),tail_right=polar(.16f,-.40f,s,c);
            draw_color(TRUE_WIND_ARROW_COLOR);
            if(hardware_is_rgb()) {
                draw_triangle_fp(tip.x,tip.y,left.x,left.y,right.x,right.y);
                draw_triangle_fp(neck_left.x,neck_left.y,tail_left.x,tail_left.y,tail_right.x,tail_right.y);
                draw_triangle_fp(neck_left.x,neck_left.y,tail_right.x,tail_right.y,neck_right.x,neck_right.y);
            } else {
                const point outline[]={tip,left,neck_left,tail_left,tail_right,neck_right,right,tip};
                for(size_t i=1;i<sizeof(outline)/sizeof(*outline);++i)
                    draw_line_fp(outline[i-1].x,outline[i-1].y,outline[i].x,outline[i].y);
            }
            label_center=polar(0,-.16f,s,c);
        }
        draw_color(std::isfinite(current.speed) && current.speed>=.05f?CURRENT_TEXT_COLOR:TEXT_COLOR);
        const std::string speed=std::isfinite(current.speed)?float_to_str(current.speed,1):"---";
        int font=std::max(12,3*r/14);
        while(draw_set_font(font,speed) && draw_text_width(speed)>r*.435f && font>6)--font;
        const int width=draw_text_width(speed),height=draw_text_height(speed);
        const int top=lroundf(label_center.y)-height/2;
        draw_text(lroundf(label_center.x)-width/2,top,speed);
        if(std::isfinite(leeway)) {
            const float angle=deg2rad(leeway),s=sinf(angle),c=cosf(angle);
            const auto start=polar(0,.45f,s,c),end=polar(0,.59f,s,c);
            const auto tip=polar(0,.68f,s,c),left=polar(-.028f,.60f,s,c),right=polar(.028f,.60f,s,c);
            draw_color(APPARENT_WIND_ARROW_COLOR);
            draw_line_fp(start.x,start.y,end.x,end.y);
            draw_triangle_fp(tip.x,tip.y,left.x,left.y,right.x,right.y);
        }
        // Keep the mono centre uncluttered. RGB has room for a larger signed
        // readout, including when another input needed for current is missing.
        if(hardware_is_rgb()) {
            const std::string angle=std::isfinite(leeway)?(leeway>0?"+":"")+float_to_str(leeway,1):"---";
            const std::string text="LWY "+angle;
            int small=std::max(9,r/8);
            while(draw_set_font(small,text) && draw_text_width(text)>r*.64f && small>6)--small;
            draw_color(TEXT_COLOR);
            const int text_x=xc-draw_text_width(text)/2;
            const int text_y=yc+lroundf(.68f*r)-draw_text_height(text);
            draw_text(text_x,text_y,text);
        }
    }
    void render() override {
        if(side<32)return;
        const float heading=display_data[TRUE_HEADING].value;
        const float course=display_data[GPS_HEADING].value;
        const float twa=display_data[TRUE_WIND_ANGLE].value;
        auto value=[](float v,int digits){return std::isfinite(v)?float_to_str(v,digits):"---";};
        corner(value(display_data[GPS_SPEED].value,1),"BSPD",false,false);
        corner(bearing_text(twa),"TWA",true,false);
        corner(bearing_text(twa+heading),"TWD",false,true);
        corner(value(display_data[TRUE_WIND_SPEED].value,0),"TWS",true,true);
        render_rings(heading);
        render_current(heading,course);
        draw_tick(twa,TRUE_WIND_ARROW_COLOR,'T');
        draw_tick(display_data[WIND_ANGLE].value,APPARENT_WIND_ARROW_COLOR,'A');

        float route;
        if(std::isfinite(heading) && display_data_get(ROUTE_INFO,route) && std::isfinite(route_info.brg)) {
            const float angle=deg2rad(resolv(route_info.brg-heading));
            const int size=std::max(2,r/25);
            draw_color(WAYPOINT_COLOR);
            draw_circle(xc+lroundf(.72f*r*sinf(angle)),yc-lroundf(.72f*r*cosf(angle)),size,size+1);
        }
        const std::string text=bearing_text(heading);
        int font=std::max(8,r/5);draw_set_font(font,"000");
        const int pad=hardware_is_rgb()?2:1,vertical_pad=pad-1;
        const int text_width=draw_text_width(text);
        const int box_w=text_width+2*pad,box_h=draw_text_height(text)+2*vertical_pad;
        const int box_x=xc-box_w/2,box_y=yc-inner_radius+(inner_thickness-box_h)/2;
        if(std::isfinite(heading) && std::isfinite(course)) {
            const float angle=deg2rad(resolv(course-heading)),s=sinf(angle),c=cosf(angle);
            const float center=(inner_radius-inner_thickness*.5f)/r;
            const float gap=(box_h*.5f+1)/r;
            draw_color(WAYPOINT_COLOR);
            for(int sign:{-1,1}) {
                const auto tip=polar(0,center+sign*gap,s,c);
                const auto a=polar(-.055f,center+sign*(gap+.08f),s,c);
                const auto b=polar(.055f,center+sign*(gap+.08f),s,c);
                draw_triangle_fp(tip.x,tip.y,a.x,a.y,b.x,b.y);
            }
        }
        if(hardware_is_rgb()) {
            draw_color(HEADING_BOX_COLOR);draw_box(box_x,box_y+1,box_w,box_h-1);
            draw_color(HEADING_TEXT_COLOR);draw_text(box_x+pad,box_y+vertical_pad-2,text);
        } else {
            // The packed monochrome writer retains its original inverse tile.
            draw_color(DISPLAY_BACKGROUND_COLOR);draw_box(box_x,box_y+1,box_w,box_h-1);
            draw_color(TEXT_COLOR);draw_text(box_x+pad,box_y+vertical_pad-1,text);
            draw_box(box_x,box_y+1,box_w,box_h-1,true);
        }
    }
    int r=0,xc=0,yc=0,outer_radius=0,outer_thickness=0,inner_radius=0,inner_thickness=0;
    std::array<float,5> current_inputs{};
    current_vector current;
    bool current_initialized=false;
};
