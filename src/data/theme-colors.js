/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
export const rgb222 = code => [(code>>4)&3,(code>>2)&3,code&3];
export const rgb888 = code => rgb222(code).map(v=>v*85);
export function rgb332(code) {
    const [r,g,b]=rgb222(code);
    return (((r<<1)|(r>>1))<<5)|(((g<<1)|(g>>1))<<2)|b;
}
export const colorHex = code => '#'+rgb888(code).map(v=>v.toString(16).padStart(2,'0')).join('');
const lightness=c=>c[0]*299+c[1]*587+c[2]*114;
export function resolveColors(definition,base) {
    const colors=Object.fromEntries(Object.keys(definition.colors).map(key=>[key,rgb888(base[key])]));
    for(const [key,rule] of Object.entries(definition.derived)) {
        const a=colors[rule.a],b=colors[rule.b||'display_background'];let c;
        switch(rule.op) {
        case 'mix': c=a.map((v,i)=>Math.floor((v*rule.shade+b[i]*(7-rule.shade)+3)/7));break;
        case 'contrast':
            c=Math.abs(lightness(colors.text)-lightness(a))>=Math.abs(lightness(colors.display_background)-lightness(a))?colors.text:colors.display_background;break;
        case 'lighter': c=lightness(a)>=lightness(b)?a:b;break;
        case 'darker': c=lightness(a)<=lightness(b)?a:b;break;
        default:c=a;
        }
        colors[key]=c;
    }
    return Object.fromEntries(Object.entries(colors).map(([key,c])=>[key,'#'+c.map(v=>v.toString(16).padStart(2,'0')).join('')]));
}
// Each shell is the RGB cube surface max(R,G,B)=value. Its projection is a
// regular hexagon with 7, 19 or 37 cells; the remaining RGB222 code is black.
export function colorShell(value) {
    const colors=[];
    for(let r=0;r<=value;++r)for(let g=0;g<=value;++g)for(let b=0;b<=value;++b)
        if(Math.max(r,g,b)===value)colors.push({code:(r<<4)|(g<<2)|b,x:(g-r)*Math.sqrt(3)/2,y:b-(r+g)/2});
    return colors.sort((a,b)=>a.y-b.y||a.x-b.x);
}
