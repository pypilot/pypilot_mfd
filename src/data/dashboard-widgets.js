/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
export function palette() {
    const s=getComputedStyle(document.body),p={theme:document.documentElement.dataset.theme || 'dark'};
    for(const key of s.getPropertyValue('--mfd-color-roles').trim().split(/\s+/))
        p[key]=s.getPropertyValue('--'+key.replaceAll('_','-')).trim();
    return p;
}
export function setup(canvas, p) {
    const r = canvas.getBoundingClientRect(), d = Math.min(devicePixelRatio || 1, 2);
    if (r.width < 2 || r.height < 2)
        return null;
    const w = Math.round(r.width * d), h = Math.round(r.height * d);
    if (canvas.width !== w || canvas.height !== h) {
        canvas.width = w;
        canvas.height = h;
    }
    const c = canvas.getContext('2d');
    c.setTransform(d, 0, 0, d, 0, 0);
    c.clearRect(0, 0, r.width, r.height);
    c.fillStyle = p.display_background;
    c.fillRect(0, 0, r.width, r.height);
    return {c, w : r.width, h : r.height};
}
export function text(c, value, x, y, size, color, align = 'left', maxWidth = Infinity) {
    c.font = '500 ' + size + 'px system-ui, sans-serif';
    if (c.measureText(String(value)).width > maxWidth)
        c.font = '500 ' + Math.max(6, size * maxWidth / c.measureText(String(value)).width) +
                 'px system-ui, sans-serif';
    c.fillStyle = color;
    c.textAlign = align;
    c.textBaseline = 'middle';
    c.fillText(String(value), x, y);
}
export const formatted = (value, meta) =>
    Number.isFinite(value) ? value.toFixed(meta?.decimals ?? 1) : '—';
// snprintf uses round-to-even at an exact halfway value. Keep the native float
// first so values such as 12.5 use the same displayed digit on LCD and browser.
export function nativeFixed(value, digits) {
    if (!Number.isFinite(value)) return '---';
    const scale=10**digits, scaled=value*scale, low=Math.floor(scaled), fraction=scaled-low;
    const rounded=fraction<.5?low:fraction>.5?low+1:low%2===0?low:low+1;
    const text=(rounded/scale).toFixed(digits);
    return !rounded && (value<0 || Object.is(value,-0)) ? '-'+text : text;
}
export const signed = angle => ((angle + 180) % 360 + 360) % 360 - 180;
function line(c, x, y, x2, y2, color, width = 1) {
    c.beginPath();
    c.moveTo(x, y);
    c.lineTo(x2, y2);
    c.strokeStyle = color;
    c.lineWidth = width;
    c.stroke();
}
// Canvas counterparts of the native text_display/gauge/stat_display classes.
// Layout is handled separately by the port of grid_display::fit.
export const nativeLabel = (widget, meta) => widget.label || meta.native_label || meta.label;
// Old saved widgets used literal colour names. Keep them readable while new
// choices use semantic palette roles, so they remain useful in every scheme.
export const textColorRole=name=>({white:'text',black:'display_background',grey:'muted_text',
    red:'gauge_dial',alert:'gauge_dial',green:'gauge_ring',success:'gauge_ring',blue:'true_wind_arrow',info:'true_wind_arrow',
    cyan:'apparent_wind_arrow',secondary_accent:'apparent_wind_arrow',magenta:'accent',highlight:'accent',
    yellow:'waypoint',caution:'waypoint',orange:'gauge_text'})[name] || name || 'text';
export function textColor(name,p) { return p[textColorRole(name)] || p.text; }
export const rangeLabel = range => ({'5m':'5m', '1h':'1h', '1d':'1d', '1m':'1m', '1y':'1y'})[range] || '5m';
export function niceNumber(v, dir = 1) {
    let scale = 1;
    while (v > 10) { v /= 10; scale *= 10; }
    const n = dir > 0 ? (v < 1 ? 1 : v < 2 ? 2 : v < 3 ? 3 : v < 5 ? 5 : 10)
                      : (v > 5 ? 5 : v > 3 ? 3 : v > 2 ? 2 : v > 1 ? 1 : 0);
    return n * scale;
}
const speedItems = ['wind_speed', 'true_wind_speed', 'gps_speed', 'water_speed'];
const windItems = ['wind_angle', 'true_wind_angle'];
const directionalItems = [...windItems, 'heel', 'rudder', 'rate_of_turn'];
// Precision is expressed in wire units. Text fields, width-dependent pressure
// formatting and converted units keep the original stream and rounding boundaries.
function numericPrecision(id, meta, options) {
    if (!meta || ['latitude','longitude','time','pressure'].includes(id) ||
        id.startsWith('route_') || id.startsWith('pypilot_') ||
        (id.includes('temperature') && options.use_fahrenheit) ||
        (id === 'depth' && options.use_depth_ft) || (windItems.includes(id) && options.use_360))
        return null;
    if (speedItems.includes(id)) return 'speed';
    if (id === 'humidity' || id === 'battery_voltage') return 2;
    return meta.decimals;
}

export function widgetSubscriptions(widgets, metas, options) {
    const requests = new Map(), histories = new Set();
    function need(id, digits = null) {
        if (!requests.has(id)) requests.set(id, digits);
        else if (requests.get(id) !== digits) {
            const old = requests.get(id);
            requests.set(id, Number.isInteger(old) && Number.isInteger(digits) ? Math.max(old, digits) : null);
        }
    }
    for (const w of widgets) {
        if (w.type === 'history' || w.type === 'stats') histories.add(w.item+'/'+w.range);
        if (w.type === 'stats') continue;
        need(w.item, w.type === 'numeric' ? numericPrecision(w.item, metas.get(w.item), options) : null);
        if (w.type === 'route') need('gps_heading');
        if (w.type === 'gps_wind')
            for (const id of ['gps_speed','gps_heading','true_heading','water_speed','leeway','wind_angle',
                              'true_wind_angle','true_wind_speed','route_bearing']) need(id);
        if (w.type === 'wind' || (w.type === 'gauge' && windItems.includes(w.item))) need('true_wind_angle');
    }
    return {values:[...requests.keys()], histories:[...histories],
            precision:Object.fromEntries([...requests].filter(([,digits]) => digits != null))};
}

export function nativeText(widget, meta, reading, width, options = {}) {
    if (typeof reading?.text === 'string') return {value:reading.text, units:reading.units || ''};
    if (!Number.isFinite(reading?.value)) return {value:'---', units:''};
    let v = Math.fround(reading.value / (meta.native_scale || 1)), units = meta.units || '', digits = meta.decimals;
    if (speedItems.includes(widget.item)) { digits = v < 10 ? 1 : 0; units = 'kt'; }
    else if (directionalItems.includes(widget.item)) {
        units = widget.item === 'rate_of_turn' ? '°/s' : '°';
        digits = windItems.includes(widget.item) ? 0 : 1;
        v = options.use_360 && windItems.includes(widget.item) ? ((v % 360) + 360) % 360 : Math.abs(v);
    } else if (widget.item.includes('temperature')) {
        if (options.use_fahrenheit) v = Math.fround(Math.fround(Math.fround(v*9)/5)+32);
        units = options.use_fahrenheit ? '°F' : '°C'; digits = 1;
    } else if (widget.item === 'depth') {
        if (options.use_depth_ft) v = Math.fround(v*3.28);
        units = options.use_depth_ft ? 'ft' : 'm'; digits = 1;
    } else if (widget.item === 'pressure') {
        if (options.use_inHg) v = Math.fround(v/33.8639);
        units = width > 50 ? ' ' : '';
        if (width > 100) units += options.use_inHg ? ' inHg' : ' mbar';
        digits = width > 100 ? 5 : width > 50 ? 4 : 3;
    } else if (widget.item === 'humidity' || widget.item === 'battery_voltage') digits = 2;
    else if (widget.item === 'air_quality') { units = 'idx'; digits = 0; }
    return {value: nativeFixed(v,digits ?? 1), units};
}
function measure(c, s, size) {
    c.font = '500 ' + size + 'px system-ui, sans-serif';
    return c.measureText(s).width;
}
function measureHeight(c, value, size) {
    c.font = '500 ' + size + 'px system-ui, sans-serif';
    c.textBaseline = 'middle';
    const m = c.measureText(value);
    const ascent = m.actualBoundingBoxAscent ?? size/2, descent = m.actualBoundingBoxDescent ?? size/2;
    return {height:Math.max(size, ascent+descent), offset:(ascent-descent)/2};
}
// Scale text with the usable page's linear dimensions, rather than its device
// resolution or the tiny remainder left after fitting a square gauge.
export const dashboardFontSize = (width, height) =>
    Math.max(12, Math.min(32, Math.sqrt(width * height) / 40));
let measurementContext;
export function minimumTextSize(widget, meta, width, height) {
    if (!['numeric', 'stats', 'pypilot'].includes(widget.type)) return {w:0, h:0};
    measurementContext ||= document.createElement('canvas').getContext('2d');
    const font = dashboardFontSize(width, height), label = nativeLabel(widget, meta);
    if (widget.type === 'stats')
        return {w:Math.ceil(measure(measurementContext, label + ' Min/Max', font) + font),
                h:Math.ceil(font * 5)};
    return {w:Math.ceil(Math.max(measure(measurementContext, label, font),
                                measure(measurementContext, '-888.8', font * 1.3)) + font),
            h:Math.ceil(font * 2.9)};
}
// Native text can place the value beside its label or underneath it. The
// browser uses scalable fonts, but uses the same available rectangle/conditions.
export function drawNativeText(c, widget, meta, reading, p, box, options = {}, centered = false) {
    let {x = 0, y = 0, w, h} = box;
    if (w < 1 || h < 1) return;
    if (!centered && options.fontSize) {
        const inset = Math.min(options.fontSize/4, w/8, h/8);
        x += inset; y += inset; w -= inset*2; h -= inset*2;
    }
    const label = nativeLabel(widget, meta), large = options.rgb ?? w > 300;
    let labelFont = options.fontSize || (large ? 30 : 13);
    if (!options.fontSize && (measure(c, label, labelFont) > w/2 || labelFont > h/2)) labelFont = large ? 21 : 9;
    // A short strip can place its label beside the value; it does not need
    // to reserve half the height for a second line of text.
    labelFont = Math.max(4, Math.min(labelFont, h));
    let labelMetrics = measureHeight(c,label,labelFont);
    while (labelFont>4 && labelMetrics.height>h) {
        labelFont = Math.max(4,labelFont-1);
        labelMetrics = measureHeight(c,label,labelFont);
    }
    const lw = centered ? 0 : measure(c, label, labelFont) + (options.fontSize || 0)*.4;
    const lh = centered ? 0 : labelMetrics.height;
    const formatted = nativeText(widget, meta, reading, w, options);
    const value = formatted.value + (w >= 30 && Math.trunc(w/h) >= 3 ? formatted.units : '');
    const directional = !centered && directionalItems.includes(widget.item) &&
                        !(windItems.includes(widget.item) && options.use_360);
    const arrow = directional && options.fontSize ? w*.15 : 0, valueWidth = w-arrow*2;
    const maximum = Math.max(4, Math.floor(directionalItems.includes(widget.item) ? h*.8 : h));
    const wantLabel = !centered && lh > 0;
    let size, tw, valueOffset=0, layout = '';
    for (let pass=0; pass<(wantLabel?2:1) && !layout; pass++) {
        const withLabel = wantLabel && pass===0;
        for (size=maximum; size>=4; size--) {
            tw = measure(c, value, size) + 2;
            const metrics = centered ? {height:size,offset:0} : measureHeight(c,value,size);
            const above = lw <= w && metrics.height + lh <= h;
            const beside = tw + lw + 1 <= valueWidth && lh <= h;
            if (tw <= valueWidth && size < h && metrics.height <= h && (!withLabel || above || beside)) {
                layout = !withLabel ? 'value' : above ? 'above' : 'beside';
                valueOffset=metrics.offset;
                break;
            }
        }
    }
    if (!layout) return;
    const below = layout === 'above', offset = layout === 'beside' ? lw+1 : 0;
    const vx = centered ? x : x + offset + (w-offset)/2;
    const vy = centered ? y : (below ? y + (lh + h)/2 : y + h/2) + valueOffset;
    const color = ['numeric','pypilot'].includes(widget.type) ? textColor(widget.text_color, p) : p.text;
    text(c, value, vx, vy, size, color, 'center', valueWidth);
    if (layout === 'above' || layout === 'beside')
        text(c, label, below ? x+w/2 : x+lw/2+1, (below ? y+lh/2 : y+h/2) + labelMetrics.offset,
             labelFont, color, 'center', w);
    if (directional) {
        const v = reading?.value;
        if (Number.isFinite(v) && v) {
            const width = w-offset;
            const a = v > 0 ? .95 : .05, b = v > 0 ? .85 : .15;
            const x1 = x+offset+width*a, x2 = x+offset+width*b, x3 = x+offset+width*(a*2+b)/3;
            const middle = y+h/2, thickness = Math.trunc(h/30)+1;
            const overlap = Math.trunc(thickness/4);
            line(c,x1,middle,x2,middle,color,thickness);
            line(c,x1,middle+overlap,x3,y+h*.35,color,thickness);
            line(c,x3,y+h*.65,x1,middle-overlap,color,thickness);
        }
    }
}
export function numeric(canvas, widget, meta, reading, p, options = {}) {
    const g = setup(canvas, p);
    if (!g) return;
    drawNativeText(g.c, widget, meta, reading, p, g, options);
    canvas.setAttribute('aria-label', nativeLabel(widget,meta) + ': ' + nativeText(widget,meta,reading,g.w,options).value);
}
export function statistics(canvas, widget, meta, state, p, options = {}) {
    const g = setup(canvas, p);
    if (!g) return;
    const {c,w,h} = g, quarter = h/4, scale = meta.native_scale || 1;
    const low = Number.isFinite(state?.low) ? state.low/scale : NaN;
    const high = Number.isFinite(state?.high) ? state.high/scale : NaN;
    const rows = [nativeLabel(widget,meta) + ' Min/Max',
                  'low: ' + nativeFixed(Math.fround(low),1),
                  'high: ' + nativeFixed(Math.fround(high),1), rangeLabel(widget.range)];
    rows.forEach((s,i) => {
        if (i === 3 && options.rangeControl) return; // The range button occupies this row.
        text(c,s,w/2,quarter*i+quarter*.4,Math.max(4,quarter*.8),
             i===3 ? p.accent : i ? p.accent : p.muted_text,'center',Math.max(1,w-(options.fontSize || 0)));
    });
}
const instruments = new WeakMap();
export function instrument(canvas, widget, meta, values, p, options = {}) {
    const g = setup(canvas,p);
    if (!g) return;
    // One logical square makes every dimension proportional, including font
    // fitting steps, stroke widths and small offsets inside shared helpers.
    // setup() has already applied device pixel ratio; this is the CSS scale.
    const {c} = g, side=480, scale=Math.min(g.w,g.h)/side;
    c.save();
    c.translate((g.w-side*scale)/2,(g.h-side*scale)/2);
    c.scale(scale,scale);
    const w=side, h=side, r=side/2, cx=w/2, cy=h/2;
    const v = values.get(widget.item)?.value, wind = widget.type === 'wind' || windItems.includes(widget.item);
    const now=performance.now(), frameTime=options.rgb===false?100:50;
    let state = instruments.get(canvas);
    if (!state) {
        state = {max:5, lower:0, time:0, nx:0, ny:0, value:NaN, trueAngle:NaN, drawn:now-frameTime};
        instruments.set(canvas,state);
    }
    // Match the native 3/4 needle and 15/16 text-position filters while
    // accounting for the browser's variable redraw interval.
    const frames=Math.max(0,(now-state.drawn)/frameTime), needleDecay=Math.pow(3/4,frames);
    let min = 0, max = 100, minAngle = -135, maxAngle = 135, tickStep=0;
    if (wind || meta.circular) { min=-180; max=180; minAngle=-180; maxAngle=180; tickStep=45; }
    else if (speedItems.includes(widget.item)) {
        const next = niceNumber(Number.isFinite(v) ? v : NaN);
        if (next > state.max) { state.max = next; state.lower = niceNumber(next,-1); }
        if (v > state.lower) state.time = now;
        if (now-state.time > 60000) { state.max=state.lower; state.lower=niceNumber(state.max,-1); }
        state.max = Math.max(5,state.max); max = state.max;
    } else if (widget.item === 'heel' || widget.item === 'pitch') { min=-40; max=40; }
    else if (widget.item === 'rudder') { min=-60; max=60; minAngle=-60; maxAngle=60; tickStep=20; }
    else if (widget.item === 'rate_of_turn') { min=-8; max=8; minAngle=-90; maxAngle=90; }
    const triangle = (points,color) => {
        c.beginPath(); c.moveTo(...points[0]); points.slice(1).forEach(p => c.lineTo(...p));
        c.closePath(); c.fillStyle=color; c.fill();
    };
    const point = (angle,radius) => [cx + Math.sin(angle*Math.PI/180)*radius, cy - Math.cos(angle*Math.PI/180)*radius];
    // Match gauge::render: ticks, labels, dial, then the ring.
    const step=tickStep || Math.max(1,Math.trunc((max-min)/8+.5));
    // gauge::render_ticks requests side/10 on the LCD. Canvas fonts can scale
    // continuously, using CSS pixels independently of device pixel ratio.
    const tickSize=Math.max(8,side/10);
    for (let val=min;val<=max;val+=step) {
        if (maxAngle>=160 && val>160) break;
        const angle=minAngle+(val-min)/(max-min)*(maxAngle-minAngle), rad=angle*Math.PI/180;
        const tip=point(angle,r-side/12), edge=point(angle,r-1), dx=3*Math.cos(rad),dy=3*Math.sin(rad);
        triangle([[edge[0]-dx,edge[1]-dy],tip,[edge[0]+dx,edge[1]+dy]],p.muted_text);
        if (side>60) {
            const [tx,ty]=point(angle,r-side/10), s=String(Math.abs(val));
            text(c,s,tx,ty+(ty>cy+side/4?-tickSize/2:ty<cy-side/4?tickSize/2:0),tickSize,p.muted_text,
                 tx>cx+side/4?'right':tx<cx-side/4?'left':'center',side/3);
        }
    }
    // Labels occupy the outside corners of the square, not a separate header.
    const label = nativeLabel(widget,meta), words = label.split(' '), first=words[0], last=words.length>1?words.at(-1):'';
    let fs = Math.max(5,side/10);
    while (fs > 5) {
        const x1=-side/2+measure(c,first,fs), x2=side/2-measure(c,last,fs), y=-side/2+fs*9/8;
        if(x1<0 && x2>0 && x1*x1+y*y>r*r*.9 && x2*x2+y*y>r*r*.9) break;
        fs--;
    }
    const left=cx-side/2, top=cy-side/2;
    text(c,first,left,top+fs/2,fs,p.accent,'left',side/2);
    text(c,last,left+side-1,top+fs/2,fs,p.accent,'right',side/2);
    const heading = ['heading','gps_heading'].includes(widget.item);
    if (!Number.isFinite(v)) state.value=NaN;
    if (Number.isFinite(v) && heading) {
        const hull=[0,-.5,.15,-.35,.2,-.25,.15,.45,-.15,.45,-.2,-.25,-.15,-.35,0,-.5];
        const a=v*Math.PI/180,cos=Math.cos(a),sin=Math.sin(a);
        c.beginPath();
        // A closed path joins the bow edges instead of leaving two butt caps.
        for (let i=0;i<hull.length-2;i+=2) {
            const x=(cos*hull[i]-sin*hull[i+1])*r+cx, y=(cos*hull[i+1]+sin*hull[i])*r+cy;
            if (i) c.lineTo(x,y); else c.moveTo(x,y);
        }
        c.closePath();c.lineJoin='miter';c.miterLimit=10;
        c.strokeStyle=p.text;c.lineWidth=Math.max(1,r/25);c.stroke();
        drawNativeText(c,widget,meta,values.get(widget.item),{...p,text:p.gauge_text},
            {x:cx,y:cy,w:side/1.8,h:side/3},options,true);
    } else if (Number.isFinite(v)) {
        state.value=Number.isFinite(state.value)?state.value*needleDecay+v*(1-needleDecay):v;
        const angle = (minAngle+(state.value-min)/(max-min)*(maxAngle-minAngle))*Math.PI/180;
        const sin=Math.sin(angle), cos=Math.cos(angle), u=1+Math.trunc(side/30);
        const decay=Math.pow(15/16,frames);
        state.nx=(-r/2*sin)*(1-decay)+state.nx*decay;
        state.ny=(r/3*cos)*(1-decay)+state.ny*decay;
        drawNativeText(c,widget,meta,values.get(widget.item),{...p,text:p.gauge_text},
            {x:cx+state.nx,y:cy+state.ny,w:side/1.8,h:side/3},options,true);
        triangle([[cx-u*cos,cy-u*sin],[cx+r*sin,cy-r*cos],[cx+u*cos,cy+u*sin]],p.gauge_dial);
    }
    c.lineWidth = Math.max(1,Math.trunc(r/30)+1); c.strokeStyle=p.gauge_ring;
    c.beginPath(); c.arc(cx,cy,Math.max(0,r-c.lineWidth/2),0,Math.PI*2); c.stroke();
    if (wind) {
        const trueAngle=values.get('true_wind_angle')?.value;
        if (Number.isFinite(trueAngle)) {
            state.trueAngle=Number.isFinite(state.trueAngle)?state.trueAngle*needleDecay+trueAngle*(1-needleDecay):trueAngle;
            const angle=state.trueAngle*Math.PI/180, x=r*Math.sin(angle), y=-r*Math.cos(angle);
            const dx=r/20*Math.cos(angle), dy=r/20*Math.sin(angle);
            triangle([[cx+x+dx,cy+y+dy],[cx+x*.6,cy+y*.6],[cx+x-dx,cy+y-dy]],p.apparent_wind_arrow);
        } else state.trueAngle=NaN;
    }
    state.drawn=now;
    c.restore();
}
