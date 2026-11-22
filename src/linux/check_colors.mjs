/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
import assert from 'node:assert/strict';
import fs from 'node:fs';
const source=fs.readFileSync(new URL('../data/theme-colors.js',import.meta.url),'utf8');
const {rgb222,rgb888,rgb332,colorShell,resolveColors}=await import('data:text/javascript;base64,'+Buffer.from(source).toString('base64'));
const definition=JSON.parse(fs.readFileSync(new URL('../data/color-schemes.json',import.meta.url),'utf8'));
assert.equal(Object.keys(definition.colors).length,10);
const all=new Set([0]),levels=[0,2,5,7];
for(let value=1;value<=3;++value) {
    const shell=colorShell(value);assert.equal(shell.length,[0,7,19,37][value]);
    assert.equal(new Set(shell.map(c=>c.x+','+c.y)).size,shell.length);
    for(const c of shell){assert.equal(Math.max(...rgb222(c.code)),value);assert(!all.has(c.code));all.add(c.code);}
    for(let step=0;step<=value;++step)assert(shell.some(c=>c.code===((value<<4)|(step<<2)|step)));
}
assert.equal(all.size,64);
for(const code of all) {
    const [r,g,b]=rgb222(code);
    assert.equal(rgb332(code),(levels[r]<<5)|(levels[g]<<2)|b);
    assert.deepEqual(rgb888(code),[r*85,g*85,b*85]);
}
const dark=definition.schemes.dark.colors;
let roles=resolveColors(definition,dark);
assert.equal(roles.ais_track,'#006d00');
roles=resolveColors(definition,{...dark,gauge_ring:48});
assert.equal(roles.ais_track,'#6d0000');
assert.equal(roles.muted_text,'#929292');
const day=resolveColors(definition,definition.schemes.day.colors);
assert.equal(day.heading_box,'#ffffff');assert.equal(day.heading_text,'#000000');
assert.equal(day.current_text,'#ffffff');assert.equal(day.apparent_wind_letter,'#000000');
console.log('PASS RGB222 7/19/37 shells, all 64 colors, replicated-bit RGB332, RGB888, ten base colors and derived shades/contrast');
