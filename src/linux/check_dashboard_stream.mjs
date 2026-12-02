/* Copyright (C) 2026 Sean D'Epagnier
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
import assert from 'node:assert/strict';
import fs from 'node:fs';

async function load(name) {
    const file = fs.readFileSync(new URL('../data/'+name, import.meta.url));
    return import('data:text/javascript;base64,'+file.toString('base64'));
}
const {widgetSubscriptions} = await load('dashboard-widgets.js');
const {DashboardStream} = await load('dashboard-stream.js');
const meta = new Map(Object.entries({heading:0, humidity:1, heel:1, pressure:1, gps_speed:1, depth:1})
    .map(([id,decimals]) => [id,{decimals}]));
const widget = (item, type='numeric') => ({item,type,range:'5m'});
const subs = (...widgets) => widgetSubscriptions(widgets, meta, {});
assert.deepEqual(subs(widget('heading'),widget('humidity'),widget('heel'),widget('pressure'),widget('gps_speed')).precision,
                 {heading:0,humidity:2,heel:1,gps_speed:'speed'});
assert.deepEqual(widgetSubscriptions([widget('depth')],meta,{use_depth_ft:true}).precision,{});
for (const type of ['gauge','history']) {
    const a=widget('heading'), b=widget('heading',type);
    for (const pair of [[a,b],[b,a]]) {
        const s=subs(...pair);
        assert.deepEqual(s.values,['heading']);assert.deepEqual(s.precision,{});
        assert.deepEqual(s.histories,type==='history'?['heading/5m']:[]);
    }
}
assert.deepEqual(subs(widget('heading','stats')),{values:[],histories:['heading/5m'],precision:{}});
assert.equal(Object.hasOwn(subs(widget('gps_speed'),widget('wind_angle','gps_wind')).precision,'gps_speed'),false);

let now=0, nextTimer=0;
let sleepTime=0;
Date.now=()=>now+sleepTime;
const timers=new Map();
globalThis.setTimeout=(fn, ms) => {
    const id=++nextTimer;
    timers.set(id,{fn,at:now+ms});
    return id;
};
globalThis.clearTimeout=id=>timers.delete(id);
function tick(ms) {
    const end=now+ms;
    for (;;) {
        const next=[...timers].sort((a,b)=>a[1].at-b[1].at)[0];
        if (!next || next[1].at>end) break;
        timers.delete(next[0]);now=next[1].at;next[1].fn();
    }
    now=end;
}
Object.defineProperty(globalThis,'performance',{value:{now:()=>now},configurable:true});
globalThis.location={protocol:'http:',host:'localhost'};
class Socket {
    sent=[];
    send(s) { this.sent.push(JSON.parse(s)); }
    receive(m) { this.onmessage({data:JSON.stringify(m)}); }
    close() { this.closed=true; } // A blackholed connection never delivers onclose.
}
globalThis.WebSocket=Socket;
const statuses=[];
const stream=new DashboardStream(()=>{},s=>statuses.push(s),()=>{});
stream.subscribe(['heading'],[],{heading:0});
const first=stream.ws;
first.receive({hello:1,epoch:'test'});
assert.deepEqual(first.sent.at(-1).precision,{heading:0});
first.receive({values:{heading:{value:123,source:'PY'}}});
tick(2000);assert.deepEqual(first.sent.at(-1),{op:'ping'});
tick(100);first.receive({pong:true});
tick(2000);assert.deepEqual(first.sent.at(-1),{op:'ping'});
tick(100);first.receive({pong:true}); // A quiet, healthy connection keeps its gauge.
assert.equal(stream.values.get('heading').value,123);
const sends=first.sent.length;
for(let i=0;i<8;i++) { tick(1000);first.receive({values:{heading:{value:123,source:'PY'}}}); }
assert.equal(first.sent.length,sends,'live updates suffice as heartbeats');
stream.subscribe(['heading'],[],{heading:1});
assert.deepEqual(first.sent.at(-1).precision,{heading:1});
const pending=stream.pageSelection('auto_enable',{});
stream.histories.set('heading/5m',{});stream.ais={};
tick(2000);assert.deepEqual(first.sent.at(-1),{op:'ping'});
tick(2999);assert.equal(stream.ready,true);
tick(1);
assert.equal(statuses.at(-1),'Connection timed out');
assert.equal(stream.ready,false);assert.equal(stream.values.size,0);assert.equal(stream.histories.size,0);
assert.equal(stream.ais,null);assert.equal(first.closed,true);
await assert.rejects(pending,/Connection lost/);
first.receive({values:{heading:{value:999}}});first.onclose();
assert.equal(stream.values.size,0);
tick(500);const second=stream.ws;assert.ok(second && second!==first);
second.receive({hello:1,epoch:'test'});
assert.deepEqual(second.sent[0],{op:'subscribe',values:['heading'],histories:[],precision:{heading:1}});
second.receive({values:{heading:{value:123}}});
assert.equal(stream.values.get('heading').value,123);
// A delayed timer in a suspended tab must not let a queued, old frame revive the gauge.
sleepTime+=5100;second.receive({values:{heading:{value:456}}});
assert.equal(stream.ready,false);assert.equal(stream.values.size,0);
console.log('PASS per-widget precision, mixed widgets, quiet/live watchdog, stale data clearing and reconnect');
