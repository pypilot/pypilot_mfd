/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
import {setup, text, dashboardFontSize} from './dashboard-widgets.js';
export const aisRanges = [.5, 1, 2, 5, 10];
export function closestApproaching(targets, range) {
    let closest = null;
    for (const s of targets)
        if (Number.isFinite(s.distance) && s.distance <= range && Number.isFinite(s.cpa) &&
            Number.isFinite(s.tcpa) && s.tcpa > 0 && (!closest || s.distance < closest.distance ||
            (s.distance === closest.distance && s.mmsi < closest.mmsi))) closest = s;
    return closest;
}
export function formatTcpa(seconds) {
    if (!Number.isFinite(seconds) || seconds <= 0) return '—';
    const n = Math.round(seconds);
    return Math.floor(n/60) + ':' + String(n%60).padStart(2,'0');
}
export function drawAis(canvas, widget, state, p, options = {}) {
    const g = setup(canvas,p);
    if (!g) return;
    const {c,w,h} = g, font = options.fontSize || dashboardFontSize(w,h), range = widget.range_nm || 1;
    const beside = w/h >= 1.4;
    const side = beside ? Math.min(h, w*.65) : Math.min(w, h*.65);
    const cx = beside ? side/2 : w/2, cy = side/2, radius = Math.max(1,side/2-font);
    const px = beside ? side+font/2 : font, py = beside ? font*2 : side+font;
    const pw = Math.max(1,beside ? w-px-font : w-font*2), ph = Math.max(1,h-py-font);
    const own = state?.own, position = Number.isFinite(own?.lat) && Number.isFinite(own?.lon);
    const motion = Number.isFinite(own?.sog) && own.sog >= 0 && (own.sog===0 || Number.isFinite(own?.cog));
    const targets = position ? [...(state?.targets.values() || [])].filter(s =>
        Number.isFinite(s.x) && Number.isFinite(s.y) && Number.isFinite(s.distance) && s.distance<=range) : [];
    const closest = closestApproaching(targets,range);
    // Geographic fixes stay fixed as ownship moves or the plot range changes.
    // Draw before rings and symbols, clipped to the radar circle.
    if (position) {
        const longitudeScale = Math.cos(own.lat*Math.PI/180)*60;
        c.save(); c.beginPath(); c.arc(cx,cy,radius,0,2*Math.PI); c.clip();
        c.strokeStyle = p.ais_track; c.lineWidth=1;
        for (const target of targets) {
            const points = state.tracks?.get(target.mmsi);
            if (!points?.length) continue;
            let started=false;
            c.beginPath();
            const point = (lat,lon) => {
                if (!Number.isFinite(lat) || !Number.isFinite(lon)) return;
                const longitude = ((lon-own.lon+540)%360)-180;
                const x=cx+longitude*longitudeScale*radius/range, y=cy-(lat-own.lat)*60*radius/range;
                if (started) c.lineTo(x,y); else {c.moveTo(x,y);started=true;}
            };
            for (const [,lat,lon] of points) point(lat,lon);
            point(target.lat,target.lon);
            c.stroke();
        }
        c.restore();
    }
    text(c,widget.label || 'AIS',font/2,font,font,p.accent);
    for (const ratio of [1,.5]) {
        c.beginPath(); c.arc(cx,cy,radius*ratio,0,2*Math.PI);
        c.strokeStyle=p.border; c.lineWidth=1; c.stroke();
    }
    text(c,'N',cx,cy-radius+font*.65,font*.8,p.muted_text,'center');
    for (const s of targets) {
        const x=cx+s.x*radius/range, y=cy-s.y*radius/range;
        const size=Math.max(3,Math.min(7,side/70));
        const color=s.mmsi===closest?.mmsi ? p.accent : !Number.isFinite(s.cog) ? p.muted_text : s.sog>1 ? p.gauge_ring : p.true_wind_arrow;
        c.save(); c.beginPath(); c.arc(cx,cy,radius,0,2*Math.PI); c.clip();
        c.beginPath();c.arc(x,y,size,0,2*Math.PI);c.strokeStyle=color;
        c.lineWidth=s.mmsi===closest?.mmsi ? 2.5 : 1.5;c.stroke();
        if (Number.isFinite(s.cog)) {
            const a=s.cog*Math.PI/180, length=size*3;
            c.beginPath();c.moveTo(x+Math.sin(a)*size,y-Math.cos(a)*size);
            c.lineTo(x+Math.sin(a)*length,y-Math.cos(a)*length);c.stroke();
        }
        c.restore();
    }
    if (position) {
        if (Number.isFinite(own.cog)) {
            const a=own.cog*Math.PI/180, size=Math.max(6,side/24);
            c.save();c.translate(cx,cy);c.rotate(a);c.beginPath();
            c.moveTo(0,-size);c.lineTo(-size*.65,size*.7);c.lineTo(size*.65,size*.7);
            c.closePath();c.fillStyle=p.gauge_dial;c.fill();c.restore();
        } else {
            c.beginPath();c.arc(cx,cy,4,0,2*Math.PI);c.fillStyle=p.gauge_dial;c.fill();
        }
    }
    const title=!state ? 'Waiting for AIS data' : !position ? 'Waiting for GPS position' : !motion ? 'Waiting for SOG / COG' :
                !targets.length ? 'No targets in range' : !closest ? 'No approaching target' : 'Closest approaching';
    text(c,title,px,py,font,p.muted_text,'left',pw);
    if (closest) {
        const row=Math.min(ph/7,font*2.6);
        const value=(n,d=1)=>Number.isFinite(n) ? n.toFixed(d) : '—';
        const rows=[['',closest.name || String(closest.mmsi)],['CPA',value(closest.cpa,2)+' nmi'],
            ['TCPA',formatTcpa(closest.tcpa)],['SOG',value(closest.sog)+' kn'],
            ['COG',value(closest.cog,0)+'°'],['Distance',value(closest.distance,2)+' nmi']];
        rows.forEach(([label,value],i)=>{
            const y=py+row*(i+1), size=Math.min(font*1.2,row*.7);
            text(c,label,px,y,size,p.muted_text,'left',pw*.42);
            text(c,value,px+pw,y,size,i ? p.text : p.accent,'right',label ? pw*.55 : pw);
        });
    }
    if (state?.truncated)
        text(c,`Showing ${state.targets.size} of ${state.total} targets`,px,h-font/2,font*.8,p.muted_text,'left',pw);
    canvas.setAttribute('aria-label',`${widget.label || 'AIS'}: ${targets.length} targets within ${range} nmi`+
        (closest ? `; closest approaching ${closest.name || closest.mmsi}` : `; ${title}`));
}
