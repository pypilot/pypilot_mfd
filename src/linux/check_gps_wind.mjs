/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
import fs from 'node:fs';
import assert from 'node:assert/strict';
const read=name=>fs.readFileSync(new URL(name,import.meta.url),'utf8');
const moduleURL=text=>'data:text/javascript;base64,'+Buffer.from(text).toString('base64');
const widgets=moduleURL(read('../data/dashboard-widgets.js'));
const {calculateCurrent,compassDigits,drawGpsWind}=await import(moduleURL(
    read('../data/dashboard-navigation.js').replace('./dashboard-widgets.js',widgets)));
const near=(actual,expected,tolerance=.0001)=>assert(Math.abs(actual-expected)<tolerance,`${actual} != ${expected}`);
function check(value,x,y) {near(value.starboard,x);near(value.forward,y);near(value.speed,Math.hypot(x,y));}
check(calculateCurrent(5,0,5,0,0),0,0);
check(calculateCurrent(6,0,5,0,0),0,1);
check(calculateCurrent(4,0,5,0,0),0,-1);
const crossing=Math.atan2(1,5)*180/Math.PI;
check(calculateCurrent(Math.sqrt(26),crossing,5,0,0),1,0);
check(calculateCurrent(Math.sqrt(26),-crossing,5,0,0),-1,0);
check(calculateCurrent(Math.sqrt(26),90+crossing,5,90,0),1,0);
check(calculateCurrent(5,20,5,10,10),0,0);
check(calculateCurrent(5,350,5,0,-10),0,0);
check(calculateCurrent(5,1,5,359,2),0,0);
check(calculateCurrent(0,NaN,0,0,NaN),0,0);
check(calculateCurrent(0,NaN,2,90,0),0,-2);
check(calculateCurrent(2,90,0,0,NaN),2,0);
for(const input of [[5,0,5,0,NaN],[5,NaN,5,0,0],[5,0,5,NaN,0],[-1,0,5,0,0],[5,0,-1,0,0],[5,0,5,0,181]])
    assert(Number.isNaN(calculateCurrent(...input).speed));
console.log('PASS Canvas current vector: flow direction, signed leeway, north wrap, zero and missing inputs');

const native=read('../main/display_gps_wind.h');
const table=native.match(/static constexpr uint8_t digits\[10\]\[16\]=\{([\s\S]*?)\n        \};/)[1];
const nativeDigits=[...table.matchAll(/\{([^{}]+)\}/g)].map(row=>[...row[1].matchAll(/p\((\d+),(\d+)\)|(254|255)/g)]
    .map(m=>m[3]?Number(m[3]):8*Number(m[1])+Number(m[2])));
assert.deepEqual(compassDigits,nativeDigits);
console.log('PASS Canvas compass digit paths match the native stroke digits');

globalThis.devicePixelRatio=1;
const commands=[];let path=[];
const context={
    font:'',fillStyle:'',strokeStyle:'',lineWidth:1,
    measureText(value){const size=Number(this.font.match(/([\d.]+)px/)[1]);return {width:value.length*size*.55,actualBoundingBoxDescent:0};},
    beginPath(){path=[];},moveTo(...p){path.push(['move',...p]);},lineTo(...p){path.push(['line',...p]);},closePath(){},
    stroke(){commands.push({op:'stroke',path:[...path],color:this.strokeStyle,width:this.lineWidth});},
    fill(){commands.push({op:'fill',path:[...path],color:this.fillStyle});},
    arc(...args){path.push(['arc',...args]);},
    fillText(value,x,y){commands.push({op:'text',value,x,y,color:this.fillStyle,font:this.font});},
    fillRect(...args){commands.push({op:'rect',args,color:this.fillStyle});},
    translate(...args){commands.push({op:'translate',args});},scale(...args){commands.push({op:'scale',args});},
    setTransform(){},clearRect(){},save(){},restore(){},rect(){},clip(){}
};
const canvas={getBoundingClientRect:()=>({width:800,height:480}),getContext:()=>context,
              setAttribute(key,value){this[key]=value;}};
const definition=JSON.parse(read('../data/color-schemes.json'));
const {resolveColors}=await import(moduleURL(read('../data/theme-colors.js')));
const schemes=Object.fromEntries(Object.entries(definition.schemes).map(([k,s])=>[k,{colors:resolveColors(definition,s.colors)}]));
const readings={gps_speed:5.5,gps_heading:125,true_heading:113,wind_angle:322,true_wind_angle:38,
                true_wind_speed:8.9,water_speed:5.2,leeway:3.5,route_bearing:200};
function draw(changes={},theme='dark') {
    commands.length=0;
    const colors={theme,...schemes[theme].colors};
    drawGpsWind(canvas,{},new Map(Object.entries({...readings,...changes}).map(([k,value])=>[k,{value}])),colors);
    for(const command of commands) {
        for(const number of command.args||[])if(typeof number==='number')assert(Number.isFinite(number));
        for(const part of command.path||[])for(const number of part.slice(1))if(typeof number==='number')assert(Number.isFinite(number));
    }
    return commands;
}
draw();
assert.deepEqual(commands.find(c=>c.op==='translate').args,[160,0]);
assert.deepEqual(commands.find(c=>c.op==='scale').args,[1,1]);
assert(commands.some(c=>c.op==='text'&&c.value==='113'&&c.color==='#000000'));
assert(commands.some(c=>c.op==='text'&&c.value==='151'));
assert(commands.some(c=>c.op==='text'&&c.value==='LWY +3.5'));
assert(!commands.some(c=>c.op==='text'&&(/kt|°/.test(c.value))));
const arrow=commands.find(c=>c.op==='fill'&&c.color==='#0000ff'&&c.path.length===7);
assert(arrow);
const current=calculateCurrent(5.5,125,5.2,113,3.5);
near(arrow.path[0][1],240+96*current.starboard/current.speed);
near(arrow.path[0][2],240-96*current.forward/current.speed);
const marker=commands.find(c=>c.op==='fill'&&c.color==='#ffff00'&&c.path[0][0]==='arc');
near(marker.path[0][1],240+.72*192*Math.sin(87*Math.PI/180));
near(marker.path[0][2],240-.72*192*Math.cos(87*Math.PI/180));
const fixedTicks=commands.filter(c=>c.op==='stroke').slice(2,38);
draw({true_heading:213});
assert.deepEqual(commands.filter(c=>c.op==='stroke').slice(2,38),fixedTicks);
assert(commands.some(c=>c.op==='text'&&c.value==='251'));
draw({true_heading:undefined});
assert(canvas['aria-label'].includes('true heading ---'));
assert(!commands.some(c=>c.op==='fill'&&c.color==='#ffff00'));
assert(!commands.some(c=>c.op==='fill'&&c.color==='#0000ff'&&c.path.length===7));
draw({leeway:undefined});
assert(canvas['aria-label'].includes('current ---'));
assert(!commands.some(c=>c.op==='fill'&&c.color==='#0000ff'&&c.path.length===7));
draw({gps_speed:5,gps_heading:118,water_speed:5,true_heading:113,leeway:5});
assert(canvas['aria-label'].includes('current 0.0'));
assert(!commands.some(c=>c.op==='fill'&&c.color==='#0000ff'&&c.path.length===7));
for(const theme of ['day','night','sky','mars']) {
    draw({},theme);
    assert(commands.some(c=>c.op==='text'&&c.value==='113'));
    if(theme==='night')assert(!commands.some(c=>['#fff','#ffffff','#ffff00','#0000ff','#00ffff'].includes(c.color)));
}
console.log('PASS Canvas GPS/wind: square bounds, true-heading reference, fixed outer ticks, current/waypoint geometry, missing data and themes');
