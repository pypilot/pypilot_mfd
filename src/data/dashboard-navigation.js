/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
import {setup,text,signed,nativeFixed} from './dashboard-widgets.js';

// Canvas versions of the existing route_display and gps_wind_display widgets.
export function drawRoute(canvas,widget,values,p) {
    const g=setup(canvas,p);if(!g)return;
    const {c,w,h}=g, bearing=values.get(widget.item)?.value, course=values.get('gps_heading')?.value;
    const error=Number.isFinite(bearing)&&Number.isFinite(course)?signed(bearing-course):0;
    const offset=Math.trunc(error/Math.max(1,Math.trunc(w/20)));
    c.strokeStyle=p.text;c.lineWidth=1;c.beginPath();
    for (const side of [-1,1]) {
        c.moveTo(w/2+offset+side*w/8,0);c.lineTo(w/2+side*w/4,h);
    }
    c.moveTo(w/2+offset,0);c.lineTo(w/2,h);c.stroke();
    canvas.setAttribute('aria-label','Route guidance'+(Number.isFinite(bearing)?': course '+nativeFixed(bearing,0)+'°':': waiting for route data'));
}

// Same calculation and conventions as main/current_vector.h. Keep float
// rounding at the input/arithmetic boundaries so displayed values match LCD.
export function calculateCurrent(sog,cog,stw,heading,leeway) {
    const f=Math.fround;
    [sog,cog,stw,heading,leeway]=[sog,cog,stw,heading,leeway].map(f);
    if(!Number.isFinite(sog)||!Number.isFinite(stw)||sog<0||stw<0||!Number.isFinite(heading)||
       (sog>0&&!Number.isFinite(cog))||
       (stw>0&&(!Number.isFinite(leeway)||Math.abs(leeway)>180)))
        return {starboard:NaN,forward:NaN,speed:NaN};
    const radians=f(Math.PI/180),ground=f(f(cog-heading)*radians),water=f(leeway*radians);
    const x=f((sog>0?f(sog*f(Math.sin(ground))):0)-(stw>0?f(stw*f(Math.sin(water))):0));
    const y=f((sog>0?f(sog*f(Math.cos(ground))):0)-(stw>0?f(stw*f(Math.cos(water))):0));
    return {starboard:x,forward:y,speed:f(Math.hypot(x,y))};
}

// The very same 4x6 stroke digits as display_gps_wind.h: 254 lifts the pen,
// 255 ends the digit. These rotate with the compass, rather than using fonts.
export const compassDigits=[
    [8,24,33,37,30,14,5,1,8,255],
    [9,16,22,254,6,38,255],
    [1,8,24,33,34,6,38,255],
    [0,32,19,27,36,37,30,6,255],
    [30,24,4,36,255],
    [32,0,3,27,36,37,30,6,255],
    [32,8,2,5,14,30,37,36,27,3,255],
    [0,32,14,255],
    [8,24,33,34,4,5,14,30,37,36,2,1,8,255],
    [35,11,2,1,8,24,33,36,30,6,255]
];
const compassDirections=Array.from({length:36},(_,i)=>[Math.sin(i*Math.PI/18),Math.cos(i*Math.PI/18)]);
const boatHull=[[0,.60],[-.08,.45],[-.16,.20],[-.18,-.12],[-.16,-.52],
                [.16,-.52],[.18,-.12],[.16,.20],[.08,.45],[0,.60]];
const bearingText=value=>Number.isFinite(value)?String(Math.round(((value%360)+360)%360)%360):'---';

export function drawGpsWind(canvas,widget,values,p) {
    const g=setup(canvas,p);if(!g)return;
    const {c,w,h}=g,side=Math.min(w,h);
    if(side<32)return;
    // Use the full RGB LCD's 480px square as the design coordinate system.
    // Everything, including text/strokes, scales together on phones and resize.
    const size=480,r=192,cx=size/2,cy=size/2;
    const outerRadius=Math.round(r*1.08),outerThickness=Math.trunc(r/12);
    const innerRadius=Math.round(r*.91),innerThickness=Math.trunc(r/7);
    const reading=id=>{const v=values.get(id)?.value;return Number.isFinite(v)?Math.fround(v):NaN;};
    const heading=reading('true_heading'),course=reading('gps_heading'),sog=reading('gps_speed');
    const twa=reading('true_wind_angle'),awsAngle=reading('wind_angle'),tws=reading('true_wind_speed');
    const leeway=reading('leeway'),bearing=reading('route_bearing');
    const current=calculateCurrent(sog,course,reading('water_speed'),heading,leeway);
    const polar=(x,y,s=0,cos=1)=>[cx+r*(x*cos+y*s),cy+r*(x*s-y*cos)];
    const line=(a,b,color=p.compass_text,width=1)=>{
        c.beginPath();c.moveTo(...a);c.lineTo(...b);c.strokeStyle=color;c.lineWidth=width;c.stroke();
    };
    const polygon=(points,color)=>{
        c.beginPath();c.moveTo(...points[0]);for(const point of points.slice(1))c.lineTo(...point);
        c.closePath();c.fillStyle=color;c.fill();
    };
    const radialTick=(s,cos,outer,inner,color=p.compass_text)=>
        line([cx+outer*s,cy-outer*cos],[cx+inner*s,cy-inner*cos],color);
    // Match the LCD's selected font sizes at 480px. Browser fonts may differ,
    // but top/width/baseline placement uses measured glyphs, with no fixed-size
    // labels as the gauge changes size. The LCD uses Droid Sans Bold.
    const font=(value,size,maxWidth=Infinity)=>{
        const select=()=>{c.font=`700 ${size}px "Droid Sans", Arial, sans-serif`;};
        select();let metrics=c.measureText(value);
        if(metrics.width>maxWidth){size*=maxWidth/metrics.width;select();metrics=c.measureText(value);}
        return {size,width:metrics.width,height:Math.max(1,size*.94+(metrics.actualBoundingBoxDescent||0))};
    };
    const write=(value,x,top,size,color=p.text,align='left',maxWidth=Infinity)=>{
        const metrics=font(value,size,maxWidth);
        c.fillStyle=color;c.textAlign=align;c.textBaseline='alphabetic';
        c.fillText(value,x,top+metrics.size*.94);return metrics;
    };
    c.save();
    c.translate((w-side)/2,(h-side)/2);c.scale(side/size,side/size);
    c.beginPath();c.rect(0,0,size,size);c.clip();c.lineCap='butt';c.lineJoin='round';
    // Native integer drawing coordinates denote pixel centres.
    c.translate(.5,.5);
    const corner=(value,label,right,bottom)=>{
        const x=right?size:0,align=right?'right':'left',top=bottom?size-52:0;
        write(value,x,top,52,p.text,align,size/3);
        write(label,x,bottom?top-24-4:52+4,24,p.muted_text,align);
    };
    corner(nativeFixed(sog,1),'BSPD',false,false);
    corner(bearingText(twa),'TWA',true,false);
    corner(bearingText(Math.fround(twa+heading)),'TWD',false,true);
    corner(nativeFixed(tws,0),'TWS',true,true);

    // draw_circle uses radius as the outside edge of a band; Canvas strokes
    // are centred on their radius, so account for half the band's thickness.
    for(const [radius,thickness] of [[outerRadius,outerThickness],[innerRadius,innerThickness]]) {
        c.beginPath();c.arc(cx,cy,radius-thickness/2,0,2*Math.PI);
        c.strokeStyle=p.panel;c.lineWidth=thickness;c.stroke();
    }
    compassDirections.forEach(([s,cos],i)=>radialTick(s,cos,outerRadius-1,
        outerRadius-outerThickness*(i%3?.40:.85),i>0&&i<=6?p.gauge_ring:i>=30?p.gauge_dial:p.compass_text));
    if(Number.isFinite(heading)) {
        const a=heading*Math.PI/180,sh=Math.sin(a),ch=Math.cos(a),height=innerThickness*.68;
        const unit=height/6,radius=innerRadius-innerThickness*.55;
        compassDirections.forEach(([s0,c0],i)=>{
            const s=s0*ch-c0*sh,cos=c0*ch+s0*sh;
            radialTick(s,cos,innerRadius,innerRadius-innerThickness*(i%3?.16:.22),p.compass_text);
            if(i%(side<120?6:3))return;
            const n=i*10,digits=[Math.trunc(n/100),Math.trunc(n/10)%10,n%10];
            digits.forEach((digit,j)=>{
                let previous=null;
                for(const code of compassDigits[digit]) {
                    if(code===255)break;
                    if(code===254){previous=null;continue;}
                    const x=(j*6+Math.trunc(code/8)-8)*unit,y=(code%8-3)*unit;
                    const next=[cx+radius*s+x*cos-y*s,cy-radius*cos+x*s+y*cos];
                    if(previous)line(previous,next,p.compass_text,1+2*Math.max(.5,height/36));
                    previous=next;
                }
            });
        });
    }

    for(let i=1;i<boatHull.length;++i)line(polar(...boatHull[i-1]),polar(...boatHull[i]),p.text);
    let speedCenter=[cx,cy];
    const hasArrow=Number.isFinite(current.speed)&&current.speed>=.05;
    if(hasArrow) {
        const s=current.starboard/current.speed,cos=current.forward/current.speed;
        polygon([[0,.50],[-.24,.04],[-.16,.04],[-.16,-.40],[.16,-.40],[.16,.04],[.24,.04]]
            .map(([x,y])=>polar(x,y,s,cos)),p.true_wind_arrow);
        speedCenter=polar(0,-.16,s,cos);
    }
    const speedText=nativeFixed(current.speed,1),speedFont=font(speedText,36,r*.435);
    write(speedText,speedCenter[0],speedCenter[1]-speedFont.height/2,speedFont.size,hasArrow?p.current_text:p.text,'center');
    if(Number.isFinite(leeway)) {
        const a=leeway*Math.PI/180,s=Math.sin(a),cos=Math.cos(a);
        line(polar(0,.45,s,cos),polar(0,.59,s,cos),p.apparent_wind_arrow);
        polygon([[0,.68],[-.028,.60],[.028,.60]].map(([x,y])=>polar(x,y,s,cos)),p.apparent_wind_arrow);
    }
    const leewayText='LWY '+(Number.isFinite(leeway)?(leeway>0?'+':'')+nativeFixed(leeway,1):'---');
    const leewayFont=font(leewayText,24,r*.64);
    write(leewayText,cx,cy+Math.round(.68*r)-leewayFont.height,leewayFont.size,p.text,'center');

    const windTick=(value,color,letter)=>{
        if(!Number.isFinite(value))return;
        const a=value*Math.PI/180,s=Math.sin(a),cos=Math.cos(a);
        const point=(x,y)=>polar(x,y,s,cos);
        polygon([point(0,.8),point(-.18,1.25),point(.18,1.25)],color);
        const stroke=(x0,y0,x1,y1)=>line(point(x0,y0),point(x1,y1),letter==='T'?p.current_text:p.apparent_wind_letter,Math.max(1,Math.round(r/45))+1);
        if(letter==='T') {
            stroke(-.065,1.22,.065,1.22);stroke(0,1.22,0,1.08);
        } else {
            stroke(-.05,1.08,0,1.22);stroke(0,1.22,.05,1.08);stroke(-.032,1.13,.032,1.13);
        }
    };
    windTick(twa,p.true_wind_arrow,'T');windTick(awsAngle,p.apparent_wind_arrow,'A');
    if(Number.isFinite(heading)&&Number.isFinite(bearing)) {
        const a=signed(bearing-heading)*Math.PI/180;
        c.beginPath();c.arc(cx+.72*r*Math.sin(a),cy-.72*r*Math.cos(a),Math.max(2,Math.trunc(r/25)),0,2*Math.PI);
        c.fillStyle=p.waypoint;c.fill();
    }
    const headingText=bearingText(heading),headingFont=font(headingText,36);
    const boxWidth=Math.ceil(headingFont.width)+4,boxHeight=Math.ceil(headingFont.height)+2;
    const boxX=cx-Math.trunc(boxWidth/2),boxY=cy-innerRadius+Math.trunc((innerThickness-boxHeight)/2);
    if(Number.isFinite(heading)&&Number.isFinite(course)) {
        const a=signed(course-heading)*Math.PI/180,s=Math.sin(a),cos=Math.cos(a);
        const center=(innerRadius-innerThickness*.5)/r,gap=(boxHeight*.5+1)/r;
        for(const sign of [-1,1])polygon([polar(0,center+sign*gap,s,cos),
            polar(-.055,center+sign*(gap+.08),s,cos),polar(.055,center+sign*(gap+.08),s,cos)],p.waypoint);
    }
    c.fillStyle=p.heading_box;c.fillRect(boxX,boxY+1,boxWidth,boxHeight-1);
    write(headingText,boxX+2,boxY-1,36,p.heading_text);
    c.restore();
    canvas.setAttribute('aria-label','GPS and wind: boat speed '+nativeFixed(sog,1)+
        ', true heading '+headingText+', true wind angle '+bearingText(twa)+
        ', true wind speed '+nativeFixed(tws,0)+', current '+speedText+' knots, leeway '+
        nativeFixed(leeway,1)+' degrees');
}
