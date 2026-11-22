/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
// Optional pure layout checks: node linux/check_dashboard_layout.mjs
import fs from 'node:fs';
import assert from 'node:assert/strict';
const source = fs.readFileSync(new URL('../data/dashboard-layout.js', import.meta.url), 'utf8');
const layout = await import('data:text/javascript;base64,' + Buffer.from(source).toString('base64'));
function bounded(grid) {
    if (!layout.isGrid(grid)) return;
    assert(grid.rows >= 1 && grid.rows <= 12 && grid.cols >= 1 && grid.cols <= 12);
    assert.equal(grid.cells.length, grid.rows * grid.cols);
    assert(grid.cells.length <= 64);
    grid.cells.forEach(bounded);
}
for (let count = 1; count <= 64; count++) {
    for (const ratio of [.01, .1, .66, 1.1, 1.6, 4, 100]) {
        const grid = {rows: 8, cols: 8, cells: Array.from({length: 64}, (_, i) => i < count ? String(i) : null)};
        const result = layout.rearrange(grid, ratio);
        bounded(result);
        assert.deepEqual(layout.usedWidgets(result), layout.usedWidgets(grid));
    }
}
const nested = {rows: 1, cols: 2, cells: [{rows: 1, cols: 2, cells: ['a', 'b']}, 'c']};
assert.equal(layout.swap(nested, [0], [0, 1]), false);
assert.equal(layout.swap(nested, [], [1]), false);
assert(layout.swap(nested, [0, 1], [1]));
assert.equal(nested.cells[1], 'b');
assert.equal(nested.cells[0].cells[1], 'c');
assert.equal(layout.aspectFor(700, 1000), 'portrait');
assert.equal(layout.aspectFor(701, 1000), 'square');
assert.equal(layout.aspectFor(1400, 1000), 'landscape');
console.log('PASS bounded aspect rearrangement, preserved widgets, cross-grid swaps and ancestor rejection');

// Compare the JavaScript fit against geometry measured from the real native
// pages, not against another copy of the fractional-track implementation.
if (process.argv[2]) {
    const {config, cases} = JSON.parse(fs.readFileSync(process.argv[2], 'utf8'));
    function canonical(node) {
        if (!node || node.empty) return null;
        const result = {rect:node.rect || [node.x,node.y,node.w,node.h], expanding:node.expanding};
        if (node.cells) Object.assign(result, {rows:node.rows, cols:node.cols, cells:node.cells.map(canonical)});
        return result;
    }
    for (const native of cases)
        for (const actual of native.pages) {
            const definition=config.pages.find(p=>p.id===actual.id);
            const tree=layout.fitLayout(layout.rootFor(definition,actual.aspect), definition.widgets,native.width,native.height);
            assert.deepEqual(canonical(tree),canonical(actual.grid),actual.id+' '+native.width+'x'+native.height);
        }
    console.log('PASS JavaScript/native page fitting in '+cases.length+' display configurations');
}

const sizes = {rows:2,cols:1,fill:false,cells:[{widget:'a',height:1/3},'b']};
assert.deepEqual(layout.usedWidgets(sizes), new Set(['a','b']));
assert.equal(layout.rearrange(sizes,1.6).fill,false);
const sized=layout.fitLayout(sizes,{a:{type:'numeric'},b:{type:'history'}},300,600);
assert.equal(sized.cells[0].h,200);
assert.equal(sized.cells[1].h,400);
const independent=layout.fitLayout({rows:1,cols:2,cells:['a',{rows:1,cols:1,fill:false,cells:['b']}]},
                                  {a:{type:'gauge',fill:true},b:{type:'gauge',fill:true}},800,480);
assert.equal(independent.cells[0].w,480);
assert.equal(independent.cells[1].w,320);
console.log('PASS independent grid expansion, per-aspect sizes, and preserved placement properties');

const gauges={a:{type:'gauge',fill:true},b:{type:'gauge',fill:true},text:{type:'numeric'}};
const spread=layout.fitLayout({rows:1,cols:2,cells:['a','b']},gauges,1001,300);
assert.deepEqual(spread.cells.map(c=>[c.x,c.w,c.h]),[[0,501,300],[501,500,300]]);
assert.deepEqual(spread.cells.map(c=>[c.content.x,c.content.y,c.content.w,c.content.h]),
                 [[100,0,300,300],[601,0,300,300]]);
const nestedSpread=layout.fitLayout({rows:1,cols:2,cells:['a',
    {rows:2,cols:1,fill:false,cells:['b','text']}]},gauges,1000,300);
assert.equal(nestedSpread.w,1000);
assert.deepEqual(nestedSpread.cells.map(c=>c.w),[710,290]);
assert.equal(nestedSpread.cells[0].content.w,300);
assert.equal(nestedSpread.cells[1].cells[0].content.w,290);
const compactOnly=layout.fitLayout({rows:1,cols:2,cells:[
    {widget:'text',width:.25,height:.2},{widget:'text',width:.25,height:.2}]},gauges,200,100);
assert.deepEqual(compactOnly.cells.map(c=>[c.w,c.h]),[[100,100],[100,100]]);
const emptySlot=layout.fitLayout({rows:1,cols:2,cells:['a',null]},gauges,800,300);
assert.equal(emptySlot.cells[1].w,10);
assert.equal(emptySlot.cells[0].content.w,300);
console.log('PASS final spare-space priority, nested grids, equal shares, centered squares and empty slots');

// A wide page used to leave A's statistics and D's lower grid only 5-10px high.
// Browser text minima must survive nested non-expanding grids and give gauges
// the remaining space without changing the default native geometry above.
const presets=JSON.parse(fs.readFileSync(new URL('../data/dashboard-presets.json',import.meta.url),'utf8'));
const pageD=presets.pages.find(p=>p.id==='display_d');
const oddHeight=layout.fitLayout(pageD.layouts.landscape,pageD.widgets,800,441);
assert.equal(oddHeight.cells[1].cells[0].h,41,'Nested rounding must not shrink the pressure field');
const minimum=widget=>widget.type==='stats' ? {w:180,h:80} : widget.type==='numeric' ? {w:110,h:40} : {w:0,h:0};
for (const [width,height] of [[1280,620],[1920,980],[1100,900],[390,840],[840,390],[1920,400]]) {
    for (const page of presets.pages) {
        const source=layout.rootFor(page,layout.aspectFor(width,height));
        const tree=layout.fitLayout(source,page.widgets,width,height,minimum);
        function check(d,bounds,node) {
            assert(d.w>=0 && d.h>=0 && d.x>=bounds.x && d.y>=bounds.y &&
                   d.x+d.w<=bounds.x+bounds.w && d.y+d.h<=bounds.y+bounds.h,
                   `${page.id} ${width}x${height}: out of bounds ${JSON.stringify(d)}`);
            if (d.cells) d.cells.forEach((c,i)=>check(c,d,node.cells[i]));
            else if (d.widget) {
                const min=minimum(page.widgets[d.widget]);
                const overrides={...page.widgets[d.widget],...(typeof node==='object'?node:{})};
                assert((overrides.width || d.w>=min.w) && (overrides.height || d.h>=min.h),
                       `${page.id} ${d.widget}: compact text lost its automatic minimum`);
            }
        }
        check(tree,{x:0,y:0,w:width,h:height},source);
    }
}
const explicitHeight=layout.fitLayout({rows:2,cols:1,fill:true,
    cells:[{widget:'plot',fill:true},{widget:'value',height:.1}]},
    {plot:{type:'history'},value:{type:'numeric'}},840,390,minimum);
assert.equal(explicitHeight.cells[1].h,39,'Explicit text height takes precedence over automatic minimum');
const compact=layout.fitLayout({rows:2,cols:1,cells:['value','stats']},
    {value:{type:'numeric'},stats:{type:'stats'}},200,120,minimum);
assert.equal(compact.cells[0].h,40);
assert.equal(compact.cells[1].h,80);
console.log('PASS readable page text reservations, nested grids and bounds across desktop/phone aspects');

const widgetsSource=fs.readFileSync(new URL('../data/dashboard-widgets.js',import.meta.url),'utf8');
const widgets=await import('data:text/javascript;base64,'+Buffer.from(widgetsSource).toString('base64'));
assert.equal(widgets.nativeText({item:'wind_speed'},{},{value:null},100).value,'---');
assert.equal(widgets.nativeText({item:'wind_speed'},{},{value:0},100).value,'0.0');
{
    const labels=[];
    const c={font:'',measureText(s){return {width:String(s).length*Number(this.font.match(/([\d.]+)px/)[1])*.5};},
        fillText(value){labels.push({value,size:Number(this.font.match(/([\d.]+)px/)[1])});}};
    for(const height of [8,10,16,24]) {
        labels.length=0;
        widgets.drawNativeText(c,{type:'numeric',item:'air_temperature'},
            {label:'Air Temp',native_label:'Air Temp',units:'°C',decimals:1},
            {value:22},{text:'white'},{w:256,h:height},{fontSize:18});
        const label=labels.find(p=>p.value==='Air Temp');
        assert(label && label.size>height/2,'Compact web rows must allow a readable side-by-side label');
    }
    console.log('PASS compact web labels: use available row height beside the value');
}
{
    const drawn=[];
    const c={font:'',measureText(s){
            const size=Number(this.font.match(/([\d.]+)px/)[1]);
            const height=size*(s==='Battery Voltage'?1.125:1),ascent=size*.67;
            return {width:String(s).length*size*.5,actualBoundingBoxAscent:ascent,actualBoundingBoxDescent:height-ascent};},
        fillText(value,x,y){const m=this.measureText(value);
            drawn.push({value,x:x-m.width/2,y:y-m.actualBoundingBoxAscent,w:m.width,h:m.actualBoundingBoxAscent+m.actualBoundingBoxDescent});}};
    for(const w of [30,50,86,120,267])for(const h of [8,10,16,20,24,40,80]) {
        drawn.length=0;
        widgets.drawNativeText(c,{type:'numeric',item:'battery_voltage'},
            {label:'Battery Voltage',native_label:'Battery Voltage',units:'V',decimals:2},
            {value:12.7},{text:'white'},{w,h},{fontSize:8});
        for(const t of drawn)assert(t.x>=-.0001 && t.y>=-.0001 && t.x+t.w<=w+.0001 && t.y+t.h<=h+.0001);
        if(drawn.length===2) {
            const [value,label]=drawn;
            assert(label.y+label.h<=value.y+.0001 || label.x+label.w<=value.x+.0001,
                   `Label must be above or beside, never overlap: ${w}x${h}`);
        }
    }
    console.log('PASS web label placement: above, beside or omitted; value stays within its cell');
}
assert.equal(widgets.niceNumber(12.3),20);
assert.equal(widgets.niceNumber(20,-1),10);
assert(widgets.dashboardFontSize(390,844)>=12);
assert(widgets.dashboardFontSize(1920,1080)>widgets.dashboardFontSize(390,844));
assert.equal(widgets.dashboardFontSize(800,480),widgets.dashboardFontSize(480,800));
console.log('PASS native-style missing readings and speed scale steps');

assert.equal(widgets.nativeFixed(12.5,0),'12');
assert.equal(widgets.nativeFixed(13.5,0),'14');
assert.equal(widgets.nativeFixed(-12.5,0),'-12');
assert.equal(widgets.nativeFixed(-.5,0),'-0');
assert.equal(widgets.nativeFixed(2.25,1),'2.2');
assert.equal(widgets.nativeText({item:'pypilot_command'},{},{value:null,text:'standby'},100).value,'standby');
assert.deepEqual(widgets.nativeText({item:'latitude'},{},{value:37.8,text:'37,47,59.95',units:'°N'},100),
                 {value:'37,47,59.95',units:'°N'});
for (const widget of [{type:'numeric'}, {type:'gauge'}, {type:'pypilot',item:'pypilot_heading'},
                      {type:'pypilot',item:'pypilot_profile'}]) {
    const tree=layout.fitLayout({rows:1,cols:1,cells:['a']},{a:widget},300,200);
    assert.equal(tree.expanding,false);assert.equal(tree.cells[0].expanding,false);
}
assert(layout.fitLayout({rows:1,cols:1,fill:true,cells:[{widget:'a',fill:true}]},
                       {a:{type:'numeric'}},300,200).cells[0].expanding);
console.log('PASS native rounding, shared coordinate/pypilot text and pypilot expansion defaults');
