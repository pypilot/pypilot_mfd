/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
(() => {
    const key='dashboard.theme', signalKey='mfd.palette.changed';
    const canonical=name=>({none:'dark',light:'day'})[name] || name;
    let selected='dark',definition,catalog,resolveColors,previewing=false,refreshPromise;
    try {selected=canonical(localStorage.getItem(key)||selected);} catch {}
    const root=document.documentElement;
    root.dataset.theme=selected; // Built-in fallback CSS works before any requests finish.

    function notify() {
        let meta=document.querySelector('meta[name="theme-color"]');
        if(!meta){meta=document.createElement('meta');meta.name='theme-color';document.head.append(meta);}
        meta.content=getComputedStyle(root).getPropertyValue('--window-background').trim();
        window.dispatchEvent(new CustomEvent('mfd-theme-change',{detail:selected}));
    }
    function paint(colors) {
        for(const [name,value] of Object.entries(resolveColors(definition,colors)))
            root.style.setProperty('--'+name.replaceAll('_','-'),value);
        const [r,g,b]=[(colors.display_background>>4)&3,(colors.display_background>>2)&3,colors.display_background&3];
        root.style.colorScheme=r*299+g*587+b*114>=1500?'light':'dark';
        notify();
    }
    function apply(name,persist=false) {
        name=canonical(name);
        if(catalog && !catalog.schemes[name])name='dark';
        selected=name;previewing=false;root.dataset.theme=name;
        if(catalog)paint(catalog.schemes[name].colors);
        else notify();
        document.querySelectorAll('[data-theme-control]').forEach(select=>select.value=name);
        if(persist)try{localStorage.setItem(key,name);}catch{}
    }
    function lcdOptions() {
        const select=document.getElementById('color_scheme');
        if(!select || !catalog)return;
        const previous=select.dataset.schemeValue || select.value || 'dark';
        select.replaceChildren(...Object.entries(catalog.schemes).map(([id,s])=>new Option(s.label,id)));
        select.value=catalog.schemes[previous]?previous:'dark';
    }
    function populate() {
        if(!catalog)return;
        for(const select of document.querySelectorAll('[data-theme-control]')) {
            select.replaceChildren(...Object.entries(catalog.schemes).map(([id,s])=>new Option(s.label,id)));
            select.value=selected;
        }
        lcdOptions();
        window.dispatchEvent(new Event('mfd-schemes-change'));
    }
    async function getJSON(path) {
        const response=await fetch(path,{cache:'no-store'});
        if(!response.ok)throw new Error('Unable to load color schemes ('+response.status+')');
        return response.json();
    }
    async function refresh() {
        if(refreshPromise)return refreshPromise;
        refreshPromise=getJSON('/api/color_schemes').then(data=>{
            catalog=data;populate();if(!previewing)apply(selected);return data;
        }).finally(()=>{refreshPromise=null;});
        return refreshPromise;
    }
    const ready=Promise.all([
        getJSON('/color-schemes.json'),import('/theme-colors.js'),getJSON('/api/color_schemes')
    ]).then(([source,module,saved])=>{
        definition=source;resolveColors=module.resolveColors;catalog=saved;
        populate();apply(selected);return api;
    });
    // Expose a failure to the editor while keeping the ordinary pages usable
    // with their built-in stylesheet if the server cannot be reached.
    ready.catch(error=>console.warn(error.message));
    const api=window.mfdTheme={
        ready,refresh,apply,lcdOptions,
        get selected(){return selected;},get definition(){return definition;},get catalog(){return catalog;},
        preview(colors){previewing=true;paint(colors);},
        endPreview(){apply(selected);},
        accept(data){catalog=data;populate();},
        changed(){try{localStorage.setItem(signalKey,String(Date.now()));}catch{}}
    };
    document.addEventListener('DOMContentLoaded',()=>{
        populate();
        for(const select of document.querySelectorAll('[data-theme-control]'))
            select.addEventListener('change',()=>apply(select.value,true));
        for(const button of document.querySelectorAll('[data-theme-editor]'))
            button.addEventListener('click',async()=>{
                button.disabled=true;
                try {await ready;const editor=await import('/theme-editor.js');await editor.openThemeEditor(api);}
                catch(error){alert(error.message);}
                finally{button.disabled=false;}
            });
        const lcd=document.getElementById('color_scheme');
        if(lcd)lcd.addEventListener('change',()=>{lcd.dataset.schemeValue=lcd.value;});
    });
    window.addEventListener('storage',event=>{
        if(event.key===key || event.key===null)apply(event.newValue||'dark');
        if(event.key===signalKey)ready.then(()=>refresh()).catch(()=>{});
    });
    // Revisit another device's saved edits without polling while a page is idle.
    document.addEventListener('visibilitychange',()=>{
        if(!document.hidden)ready.then(()=>refresh()).catch(()=>{});
    });
})();
