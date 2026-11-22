/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
import fs from 'node:fs';
import assert from 'node:assert/strict';
const source = name => fs.readFileSync(new URL('../data/'+name,import.meta.url),'utf8');
const moduleURL = text => 'data:text/javascript;base64,'+Buffer.from(text).toString('base64');
const {DashboardStream} = await import(moduleURL(source('dashboard-stream.js')));
// Exercise the real message handler without opening a network connection.
const stream=Object.assign(Object.create(DashboardStream.prototype),{
    valueIds:['ais'], changed(){}, ais:null
});
const update = ais => stream.message({ais});
update({reset:true, targets:[{mmsi:1,lat:0,lon:0}], tracks:[
    {mmsi:1,reset:true,first:1000,points:[[1000,0,0],[16000,0,.001]]}
]});
update({targets:[{mmsi:1,lat:0,lon:.002}]});
assert.equal(stream.ais.tracks.get(1).length,2);
update({tracks:[{mmsi:1,first:1000,points:[[31000,0,.002]]}]});
assert.equal(stream.ais.tracks.get(1).length,3);
update({tracks:[{mmsi:1,first:16000,points:[]}]});
assert.deepEqual(stream.ais.tracks.get(1).map(p=>p[0]),[16000,31000]);
update({tracks:[{mmsi:1,first:16000,points:[[31000,0,.002]]}]});
assert.equal(stream.ais.tracks.get(1).length,2);
update({tracks:[{mmsi:1,first:null,points:[]}]});
assert.deepEqual(stream.ais.tracks.get(1),[]);
update({removed:[1]});
assert(!stream.ais.targets.size && !stream.ais.tracks.size);
update({reset:true,targets:[{mmsi:2}],tracks:[{mmsi:2,reset:true,first:1,points:[[1,1,1]]}]});
assert.equal(stream.ais.tracks.get(2).length,1);
console.log('PASS browser AIS track merging: metadata updates, deltas, expiry, duplicate suppression and reset');

const widgetsURL=moduleURL(source('dashboard-widgets.js'));
const {drawAis}=await import(moduleURL(source('dashboard-ais.js').replace('./dashboard-widgets.js',widgetsURL)));
globalThis.devicePixelRatio=1;
const commands=[];
const context=new Proxy({measureText:value=>({width:String(value).length*6})},{
    get(object,key) { return key in object ? object[key] : (...args)=>commands.push([key,...args]); },
    set(object,key,value) {object[key]=value;commands.push(['set',key,value]);return true;}
});
const canvas={getBoundingClientRect:()=>({width:480,height:300}),getContext:()=>context,setAttribute(){}};
const definition=JSON.parse(source('color-schemes.json'));
const {resolveColors}=await import(moduleURL(source('theme-colors.js')));
const palette={theme:'dark',...resolveColors(definition,definition.schemes.dark.colors)};
const state={own:{lat:0,lon:179.999,sog:0,cog:0},targets:new Map([[1,
    {mmsi:1,lat:0,lon:-179.998,x:.18,y:0,distance:.18,sog:1,cog:90}
]]),tracks:new Map([[1,[[1000,0,179.999],[16000,0,-179.999]]]])};
drawAis(canvas,{range_nm:1},state,palette,{fontSize:12});
let start=commands.findIndex(c=>c[0]==='set'&&c[1]==='strokeStyle'&&c[2]==='#006d00');
assert(start>0 && commands.slice(0,start).some(c=>c[0]==='clip'));
let path=commands.slice(start).filter(c=>c[0]==='moveTo'||c[0]==='lineTo').slice(0,3);
assert.equal(path.length,3);
assert(Math.abs(path[0][1]-150)<.001);
assert(Math.abs(path[1][1]-(150+.12*138))<.001); // Dateline crossing is .002°, not 359.998°.
assert(Math.abs(path[2][1]-(150+.18*138))<.001);
commands.length=0;state.own.lon=-179.999;
drawAis(canvas,{range_nm:.5},state,palette,{fontSize:12});
start=commands.findIndex(c=>c[0]==='set'&&c[1]==='strokeStyle'&&c[2]==='#006d00');
path=commands.slice(start).filter(c=>c[0]==='moveTo'||c[0]==='lineTo').slice(0,3);
assert(Math.abs(path[0][1]-(150-.12*138/.5))<.001);
assert(Math.abs(path[1][1]-150)<.001);
assert(Math.abs(path[2][1]-(150+.06*138/.5))<.001);
console.log('PASS browser AIS track projection: dateline, ownship motion, range changes and plot clipping');
