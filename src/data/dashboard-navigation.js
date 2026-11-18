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
    c.strokeStyle=p.fg;c.lineWidth=1;c.beginPath();
    for (const side of [-1,1]) {
        c.moveTo(w/2+offset+side*w/8,0);c.lineTo(w/2+side*w/4,h);
    }
    c.moveTo(w/2+offset,0);c.lineTo(w/2,h);c.stroke();
    canvas.setAttribute('aria-label','Route guidance'+(Number.isFinite(bearing)?': course '+nativeFixed(bearing,0)+'°':': waiting for route data'));
}

export function drawGpsWind(canvas,widget,values,p) {
    const g=setup(canvas,p);if(!g)return;
    const {c,w,h}=g,r=Math.min(w,h)*.4,cx=w/2,cy=h/2,ht=r/3,small=r/4;
    const reading=id=>{const v=values.get(id)?.value;return Number.isFinite(v)?v:NaN;};
    const normalized=v=>Number.isFinite(v)?((v%360)+360)%360:NaN;
    const speed=reading('gps_speed'),angle=normalized(reading('true_wind_angle')),
          heading=reading('gps_heading'),direction=normalized(reading('true_wind_angle')+heading),
          trueSpeed=reading('true_wind_speed');
    text(c,nativeFixed(Math.fround(speed),1),0,ht/2,ht,p.fg,'left',w/3);
    text(c,'BSPD',0,ht+small/2,small,p.muted,'left',w/3);
    text(c,nativeFixed(Math.fround(angle),0),w,ht/2,ht,p.fg,'right',w/3);
    text(c,'TWA',w,ht+small/2,small,p.muted,'right',w/3);
    text(c,nativeFixed(Math.fround(direction),0),0,h-ht/2,ht,p.fg,'left',w/3);
    text(c,'TWD',0,h-ht*1.5+small/2,small,p.muted,'left',w/3);
    text(c,nativeFixed(Math.fround(trueSpeed),0),w,h-ht/2,ht,p.fg,'right',w/3);
    text(c,'TWS',w,h-ht*1.5+small/2,small,p.muted,'right',w/3);
    c.beginPath();c.arc(cx,cy,r,0,2*Math.PI);c.strokeStyle=p.muted;c.lineWidth=Math.max(1,r/20);c.stroke();
    const triangle=(points,color)=>{
        c.beginPath();c.moveTo(...points[0]);for(const point of points.slice(1))c.lineTo(...point);
        c.closePath();c.fillStyle=color;c.fill();
    };
    const tick=(value,color)=>{
        if(!Number.isFinite(value))return;
        const a=value*Math.PI/180,s=Math.sin(a),cos=Math.cos(a),inner=r*.8,outer=r*1.25,half=r/20;
        triangle([[cx+inner*s,cy+inner*cos],[cx+outer*s-half*cos,cy+outer*cos+half*s],
                  [cx+outer*s+half*cos,cy+outer*cos-half*s]],color);
    };
    tick(reading('true_wind_angle'),p.tws);tick(reading('wind_angle'),p.aws);
    const top=cy-r-ht/2;
    text(c,nativeFixed(Math.fround(heading),0),cx,top+small/2,small,p.fg,'center',ht*2.5);
    c.strokeStyle=p.fg;c.lineWidth=1;c.strokeRect(cx-ht*1.25,top,ht*2.5,ht);
    triangle([[cx,cy-r*8/9],[cx-r/10,cy-r*7/9],[cx+r/10,cy-r*7/9]],p.accent);
    triangle([[cx,cy-r*9/8],[cx-r/10,Math.max(0,cy-r*9/7)],[cx+r/10,Math.max(0,cy-r*9/7)]],p.accent);
    canvas.setAttribute('aria-label','GPS and wind: boat speed '+nativeFixed(Math.fround(speed),1)+
        ', true wind angle '+nativeFixed(Math.fround(angle),0)+', true wind speed '+nativeFixed(Math.fround(trueSpeed),0));
}
