/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
import {colorHex} from './theme-colors.js';
import {pickColor} from './theme-picker.js';

let dialog,style;
function stylesheet() {
    if(!style)style=new Promise((resolve,reject)=>{
        const link=document.createElement('link');link.rel='stylesheet';link.href='/theme-editor.css';
        link.onload=resolve;link.onerror=()=>{style=null;reject(new Error('Unable to load the color editor'));};document.head.append(link);
    });
    return style;
}
function save(message) {
    return new Promise((resolve,reject)=>{
        const socket=new WebSocket((location.protocol==='https:'?'wss://':'ws://')+location.host+'/ws_dashboard');
        let finished=false;
        const done=(error,data)=>{if(finished)return;finished=true;clearTimeout(timer);socket.close();error?reject(error):resolve(data);};
        const timer=setTimeout(()=>done(new Error('Saving color schemes timed out')),10000);
        socket.onmessage=event=>{
            let reply;try{reply=JSON.parse(event.data);}catch{return;}
            if(reply.error)done(new Error(reply.error));
            else if(reply.hello)socket.send(JSON.stringify({op:'color_schemes',...message}));
            else if(reply.schemes)done(null,reply);
        };
        socket.onerror=()=>done(new Error('Cannot connect to save color schemes'));
        socket.onclose=()=>{if(!finished)done(new Error('Connection closed before color schemes were saved'));};
    });
}
export async function openThemeEditor(theme) {
    if(dialog?.open){dialog.focus();return;}
    await stylesheet();await theme.refresh();
    if(!dialog) {
        dialog=document.createElement('dialog');dialog.id='theme-editor';
        dialog.innerHTML=`<h2>Color schemes</h2>
          <label class="scheme-select">Scheme <select aria-label="Scheme to edit"></select></label>
          <p class="scheme-note">10 base colors. Dim shades and contrasting text follow automatically.</p>
          <div class="scheme-colors"></div><p class="scheme-status" role="status"></p>
          <div class="scheme-actions"><button data-action="restore">Restore</button><button data-action="delete">Delete</button>
          <button data-action="restore-all">Restore all</button>
          <button data-action="new">New</button><button data-action="cancel">Cancel</button><button data-action="save">Save</button></div>`;
        document.body.append(dialog);
    }
    const $=selector=>dialog.querySelector(selector),select=$('select'),status=$('.scheme-status');
    let snapshot=theme.catalog,id=theme.selected,draft,busy=false,dirty=false;
    function options() {
        select.replaceChildren(...Object.entries(snapshot.schemes).map(([key,s])=>new Option(s.label,key)));
        select.value=id;
    }
    function load() {
        draft={...snapshot.schemes[id].colors};dirty=false;status.textContent='';options();
        $('[data-action=restore]').hidden=!snapshot.schemes[id].builtin;
        $('[data-action=delete]').hidden=!!snapshot.schemes[id].builtin;
        const fields=Object.entries(theme.definition.colors).map(([key,meta])=>{
            const button=document.createElement('button');button.type='button';button.className='scheme-color';button.dataset.color=key;
            const chip=document.createElement('span');chip.className='color-chip';chip.setAttribute('aria-hidden','true');chip.style.setProperty('--swatch',colorHex(draft[key]));
            const label=document.createElement('span');label.textContent=meta.label;button.append(chip,label);
            button.onclick=async()=>{
                const before=draft[key];
                const result=await pickColor(before,meta.label,value=>{draft[key]=value;chip.style.setProperty('--swatch',colorHex(value));theme.preview(draft);});
                if(result!==null && result!==before)dirty=true;
            };
            return button;
        });
        $('.scheme-colors').replaceChildren(...fields);theme.preview(draft);
    }
    function controls(disabled) {
        busy=disabled;dialog.querySelectorAll('button,select').forEach(el=>el.disabled=disabled);
    }
    async function write(action,target=id,label=snapshot.schemes[id].label,stayOpen=false) {
        controls(true);status.textContent='Saving…';
        try {
            snapshot=await save({action,id:target,label,colors:draft,revision:snapshot.revision});
            theme.accept(snapshot);theme.changed();
            if(action==='save') {
                theme.apply(target,true);
                if(stayOpen){id=target;load();status.textContent='New scheme created.';}
                else dialog.close();
            }
            else {
                id=action==='delete' || !snapshot.schemes[target]?'dark':target;
                if(!snapshot.schemes[theme.selected])theme.apply('dark',true);
                load();status.textContent=action==='restore_all'?'All default schemes restored; custom schemes deleted.':
                    action==='restore'?'Default colors restored.':'Custom scheme deleted.';
            }
        } catch(error){status.textContent=error.message;}
        finally{controls(false);}
    }
    select.onchange=()=>{
        if(dirty && !confirm('Discard the unsaved color changes?')){select.value=id;return;}
        id=select.value;load();
    };
    $('[data-action=save]').onclick=()=>write('save');
    $('[data-action=new]').onclick=()=>{
        const name=prompt('Name for the new color scheme:',snapshot.schemes[id].label+' copy');
        if(name===null)return;
        const label=name.trim();if(!label || new TextEncoder().encode(label).length>48){status.textContent='Use a name of 1–48 bytes.';return;}
        let slug=label.toLowerCase().replace(/[^a-z0-9]+/g,'_').replace(/^_+|_+$/g,'').slice(0,24);
        if(!/^[a-z]/.test(slug))slug=('scheme_'+slug).slice(0,24);
        if(slug==='none'||slug==='light')slug='scheme_'+slug;
        let target=slug,index=2;while(snapshot.schemes[target])target=slug+'_'+index++;
        write('save',target,label,true);
    };
    $('[data-action=restore]').onclick=()=>{if(confirm('Restore this scheme to its built-in colors?'))write('restore');};
    $('[data-action=restore-all]').onclick=()=>{
        if(confirm('Delete all custom color schemes and restore every built-in scheme to its default colors? Displays using a custom scheme will return to Dark.'))write('restore_all');
    };
    $('[data-action=delete]').onclick=()=>{if(confirm('Delete this custom color scheme? Displays using it will return to Dark.'))write('delete');};
    $('[data-action=cancel]').onclick=()=>dialog.close();
    dialog.oncancel=event=>{if(busy)event.preventDefault();};
    dialog.onclose=()=>theme.endPreview();
    load();dialog.showModal();
}
