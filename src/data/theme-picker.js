/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
import {rgb222,colorHex,colorShell} from './theme-colors.js';

let dialog;
export function pickColor(initial,label,preview) {
    if(!dialog) {
        dialog=document.createElement('dialog');dialog.id='theme-color-picker';
        dialog.innerHTML=`<form method="dialog">
          <h2></h2><div class="picker-readout"><span class="picker-sample"></span><output></output></div>
          <label class="brightness-label" for="theme-brightness"><span>Brightness</span><span class="brightness-name"></span></label>
          <input id="theme-brightness" type="range" min="1" max="3" step="1">
          <div class="brightness-stops" aria-hidden="true"><span>Dark</span><span>Light</span><span>Bright</span></div>
          <div class="picker-grays" role="group" aria-label="Grays"><span>Grays</span></div>
          <div class="picker-map-area"><div class="picker-black"><button type="button" class="gray-swatch" aria-label="Black"></button><span>Black</span></div>
          <div class="picker-map" role="group" aria-label="Color map"></div></div>
          <div class="scheme-actions"><span class="picker-count"></span><button value="cancel">Cancel</button><button value="apply">Use color</button></div>
        </form>`;
        document.body.append(dialog);
    }
    const $=s=>dialog.querySelector(s),map=$('.picker-map'),slider=$('input'),grayBox=$('.picker-grays');
    const names=['','Dark','Light','Bright'];
    let value=Math.max(...rgb222(initial))||3,anchor=rgb222(initial).map(v=>v/value),black=initial===0,drawn=0,buttons=[];
    if(black)anchor=[1,1,1];
    const selected=()=>{const [r,g,b]=anchor.map(v=>Math.round(v*value));return black?0:(r<<4)|(g<<2)|b;};
    function paint(button,code) {
        button.dataset.code=code;button.style.setProperty('--swatch',colorHex(code));
        const [r,g,b]=rgb222(code);button.style.setProperty('--mark',r*299+g*587+b*114>1650?'#000':'#fff');
        button.setAttribute('aria-label',colorHex(code).toUpperCase());
    }
    grayBox.querySelectorAll('button').forEach(b=>b.remove());
    const grays=[1,2,3].map(v=>{
        const b=document.createElement('button');b.type='button';b.className='gray-swatch';paint(b,(v<<4)|(v<<2)|v);
        b.onclick=()=>{value=v;anchor=[1,1,1];black=false;render();};grayBox.append(b);return b;
    });
    const blackButton=$('.picker-black button');paint(blackButton,0);
    blackButton.onclick=()=>{black=true;render();};
    function render() {
        if(drawn!==value) {
            drawn=value;const width=Math.sqrt(3)*value+1.32,height=2*value+1.16;
            map.style.maxWidth=70*width+'px';map.style.aspectRatio=width+'/'+height;
            buttons=colorShell(value).map(c=>{
                const button=document.createElement('button');button.type='button';button.className='color-tile';paint(button,c.code);
                button.style.left=(50+c.x/width*100)+'%';button.style.top=(50+c.y/height*100)+'%';
                button.style.width=1.12/width*100+'%';button.style.height=.97/height*100+'%';
                const level=value;button.onclick=()=>{anchor=rgb222(c.code).map(v=>v/level);black=false;render();};
                return button;
            });
            map.replaceChildren(...buttons);$('.picker-count').textContent=buttons.length+' colors';
        }
        slider.value=value;slider.setAttribute('aria-valuetext',names[value]);$('.brightness-name').textContent=names[value];
        const code=selected();$('output').textContent=colorHex(code).toUpperCase();$('.picker-sample').style.background=colorHex(code);
        [...buttons,...grays,blackButton].forEach(b=>b.setAttribute('aria-pressed',Number(b.dataset.code)===code?'true':'false'));
        preview(code);
    }
    slider.oninput=()=>{value=Number(slider.value);render();};
    $('h2').textContent=label;dialog.returnValue='cancel';dialog.oncancel=()=>{dialog.returnValue='cancel';};
    render();dialog.showModal();
    return new Promise(resolve=>{
        dialog.onclose=()=>{const accepted=dialog.returnValue==='apply';if(!accepted)preview(initial);resolve(accepted?selected():null);};
    });
}
