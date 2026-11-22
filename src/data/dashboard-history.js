/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
import {setup, text, formatted, signed, niceNumber, drawNativeText} from './dashboard-widgets.js';
const centers = new Map();
// Native history_display geometry: the trace uses the entire widget, with
// labels overlaid. The history transport and per-widget range stay unchanged.
export function drawHistory(canvas, widget, meta, state, reading, p, identity, options = {}) {
    const g = setup(canvas,p);
    if (!g) return;
    const {c,w,h}=g, vertical=widget.orientation==='vertical';
    const fs=Math.max(4,(vertical?Math.min(w,h):h)/12), scale=meta.native_scale || 1;
    drawNativeText(c,widget,meta,reading,{...p,text:p.text},
                   {x:w/4,y:3,w:w*3/5,h:h/10},options);
    if (!state || state.loading || state.error) {
        text(c,state?.error || 'Loading history…',w/2,h/2,Math.min(16,h/10),p.muted_text,'center',w);
        return;
    }
    const now=state.now+(performance.now()-state.received)/1000, duration=state.duration;
    const raw=state.data.filter(v=>v[0]>=now-duration && v[0]<=now);
    let center=centers.get(identity)||0;
    const last=Number.isFinite(reading?.value)?reading.value:[...raw].reverse().find(p=>p[1]!==null)?.[1];
    if(meta.circular && Number.isFinite(last)) {
        const a=Math.abs(signed(last));
        if(!center && a>120) center=180;
        else if(center===180 && a<60) center=0;
        centers.set(identity,center);
    }
    const value=v=>meta.circular?signed(v-center)+center:v/scale;
    const high=Number.isFinite(state.high)?state.high/scale:NaN;
    const low=Number.isFinite(state.low)?state.low/scale:NaN;
    const zero=['wind_speed','true_wind_speed','gps_speed','water_speed','depth'].includes(widget.item);
    let lo=zero?0:low-(high-low)/8, hi=zero?niceNumber(high):high+(high-low)/8;
    const digits=zero?0:3;
    if(meta.circular) {lo=center-180; hi=center+180;}
    if(!Number.isFinite(lo)||!Number.isFinite(hi)) {lo=0;hi=1;}
    if(hi<=lo) {lo-=.5;hi+=.5;}
    c.save();c.beginPath();c.rect(0,0,w,h);c.clip();
    c.strokeStyle=p.gauge_text;c.lineWidth=1;c.beginPath();
    let previous=null;
    for(const [t,v] of raw) {
        if(!Number.isFinite(v)) {previous=null;continue;}
        const mapped=value(v), age=(now-t)/duration;
        const x=vertical?(mapped-lo)/(hi-lo)*(w-1):w-1-age*w;
        const y=vertical?age*h:h-1-(mapped-lo)/(hi-lo)*(h-1);
        if(!previous || t-previous.t>duration/60 || (meta.circular&&Math.abs(mapped-previous.v)>180))
            c.moveTo(x,y);
        else c.lineTo(x,y);
        previous={t,v:mapped};
    }
    c.stroke();c.restore();
    if(vertical) {
        const y=h-fs/2, width=Math.max(1,w/3-2);
        text(c,formatted(lo,{decimals:digits}),0,y,fs,p.text,'left',width);
        text(c,formatted((lo+hi)/2,{decimals:digits+1}),w/2,y,fs,p.text,'center',width);
        text(c,formatted(hi,{decimals:digits}),w,y,fs,p.text,'right',width);
    } else {
        text(c,formatted(hi,{decimals:digits}),0,fs/2,fs,p.text,'left',w/4);
        text(c,formatted((lo+hi)/2,{decimals:digits+1}),0,h/2-4+fs/2,fs,p.text,'left',w/4);
        text(c,formatted(lo,{decimals:digits}),0,h-8,fs,p.text,'left',w/4);
    }
    if(h>100)
        text(c,'low: '+formatted(low,{decimals:digits})+'  high: '+formatted(high,{decimals:digits}),
             w/2,h-fs*1.5,fs,p.apparent_wind_arrow,'center',w);
}
