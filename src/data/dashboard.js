/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
import {aspects, aspectFor, clone, rootFor, usedWidgets, mountGrid} from './dashboard-layout.js';
import {DashboardStream} from './dashboard-stream.js';
import {palette, numeric, instrument, statistics, dashboardFontSize, minimumTextSize} from './dashboard-widgets.js';
const $ = id => document.getElementById(id);
const prefs = {
    get(key, fallback) {
        try {
            return localStorage.getItem('dashboard.' + key) || fallback;
        } catch {
            return fallback;
        }
    },
    set(key, value) {
        try {
            localStorage.setItem('dashboard.' + key, value);
        } catch {
        }
    }
};
const app = {
    config : null,
    revision : 0,
    pageId : prefs.get('page', ''),
    editing : false,
    saving : false,
    selectionBusy : false,
    pendingEnabled : null,
    selectionRevision : 0,
    disabledPages : new Set(),
    builtinPages : new Map(),
    selected : null,
    aspect : 'landscape',
    metas : new Map(),
    records : [],
    editor : null
};
let frame = 0, historyDraw, historyImport, aisDraw, aisImport, navigation, navigationImport, toastTimer;
function toast(message) {
    $('message').textContent = message;
    $('message').hidden = false;
    clearTimeout(toastTimer);
    toastTimer = setTimeout(() => $('message').hidden = true, 6000);
}
function page() { return app.config.pages.find(p => p.id === app.pageId) || orderedPages()[0].page; }
function builtin(p) { return Object.hasOwn(p, 'builtin') ? p.builtin : app.builtinPages.get(p.id) || ''; }
function pageLetters() {
    const used = new Set(); let custom = 26;
    return app.config.pages.map(p => {
        const id = builtin(p), letter = id ? id.slice(-1).toUpperCase() : '';
        if (letter && !used.has(letter)) { used.add(letter); return letter; }
        let n = ++custom, result = '';
        while (n) { --n; result = String.fromCharCode(65+n%26)+result; n = Math.floor(n/26); }
        return result;
    });
}
function orderedPages() {
    const letters = pageLetters();
    return app.config.pages.map((page, i) => ({page, letter:letters[i]})).sort((a, b) =>
        a.letter.length - b.letter.length || a.letter.localeCompare(b.letter));
}
function enabled(p) { return !app.disabledPages.has(p.id); }
function updatePageControls() {
    if (!app.config) return;
    $('page-enabled').checked = app.pendingEnabled?.id === page().id ? app.pendingEnabled.enabled : enabled(page());
    const disabled = app.editing || app.saving || app.selectionBusy || !stream.ready;
    $('page-enabled').disabled = disabled;
    $('auto-enable').disabled = disabled;
    const count = app.config.pages.filter(enabled).length;
    const available = count > 1 || count === 1 && !enabled(page());
    $('previous').disabled = $('next').disabled = !available || app.saving || app.selectionBusy;
    $('page-select').disabled = app.saving || app.selectionBusy;
    $('edit').disabled = app.saving || app.selectionBusy;
    $('page-select').replaceChildren(...orderedPages().map(({page:p, letter}) =>
        new Option(letter + ' ' + p.name + (enabled(p) ? '' : ' (disabled)'), p.id)));
    $('page-select').value = page().id;
}
function selectionChanged(selection) {
    if (!selection) { app.selectionRevision = 0; updatePageControls(); return; }
    if (selection.revision < app.selectionRevision) return;
    app.selectionRevision = selection.revision;
    app.disabledPages = new Set(selection.disabled);
    updatePageControls();
}
function root() { return rootFor(page(), app.aspect); }
function requestDraw() {
    if (!frame)
        frame = requestAnimationFrame(draw);
}
function draw() {
    frame = 0;
    const p = palette(), options = {...app.display,
        fontSize:dashboardFontSize($('stage').clientWidth, $('stage').clientHeight)};
    for (const r of app.records) {
        const meta = app.metas.get(r.widget.item);
        if (!meta)
            continue;
        if (r.widget.type === 'numeric' || r.widget.type === 'pypilot')
            numeric(r.canvas, r.widget, meta, stream.values.get(r.widget.item), p, options);
        else if (r.widget.type === 'stats')
            statistics(r.canvas, r.widget, meta, stream.histories.get(r.widget.item + '/' + r.widget.range),
                       p, {...options, rangeControl:true});
        else if (r.widget.type === 'history') {
            if (historyDraw)
                historyDraw(r.canvas, r.widget, meta,
                            stream.histories.get(r.widget.item + '/' + r.widget.range),
                            stream.values.get(r.widget.item), p, page().id + '/' + r.id, options);
        } else if (r.widget.type === 'ais') {
            if (aisDraw) aisDraw(r.canvas, r.widget, stream.ais, p, options);
        } else if (r.widget.type === 'route' || r.widget.type === 'gps_wind') {
            if (navigation) (r.widget.type === 'route' ? navigation.drawRoute : navigation.drawGpsWind)
                (r.canvas,r.widget,stream.values,p,options);
        } else
            instrument(r.canvas, r.widget, meta, stream.values, p, options);
    }
}
function size() {
    const workspace = $('workspace'), stage = $('stage');
    const style = getComputedStyle(workspace),
          w = workspace.clientWidth - parseFloat(style.paddingLeft) - parseFloat(style.paddingRight),
          h = workspace.clientHeight - parseFloat(style.paddingTop) - parseFloat(style.paddingBottom);
    if (app.editing) {
        const ratio = aspects[app.aspect], width = Math.max(1, Math.min(w, h * ratio));
        stage.style.width = width + 'px';
        stage.style.height = width / ratio + 'px';
    } else {
        stage.style.width = '100%';
        stage.style.height = '100%';
        const aspect = aspectFor(w, h);
        if (app.config && aspect !== app.aspect) {
            app.aspect = aspect;
            render();
            return;
        }
    }
    stage.style.setProperty('--dashboard-font-size', dashboardFontSize(stage.clientWidth, stage.clientHeight) + 'px');
    app.layout?.();
    requestDraw();
}
function render() {
    if (!app.config)
        return;
    app.pageId = page().id;
    prefs.set('page', app.pageId);
    updatePageControls();
    $('stage').replaceChildren();
    app.records = [];
    const values = [], histories = [];
    app.layout = mountGrid(root(), page().widgets, $('stage'), (cell, id, widget) => {
        const canvas = document.createElement('canvas');
        canvas.className = 'widget';
        canvas.role = 'img';
        canvas.setAttribute('aria-label',
                            widget.label || app.metas.get(widget.item)?.label || widget.type);
        cell.append(canvas);
        app.records.push({canvas, id, widget});
        values.push(widget.item);
        if (widget.type === 'route') values.push('gps_heading');
        if (widget.type === 'gps_wind') values.push('gps_speed','gps_heading','true_heading','water_speed','leeway',
                                                 'wind_angle','true_wind_angle','true_wind_speed','route_bearing');
        if (widget.type === 'ais') {
            const select = document.createElement('select');
            select.className = 'ais-range'; select.setAttribute('aria-label', 'AIS range');
            for (const range of [.5,1,2,5,10]) select.add(new Option(range+' nmi',range));
            select.value = widget.range_nm;
            select.disabled = app.saving;
            const pageId = page().id;
            select.onchange = () => setRange(pageId,id,'range_nm',Number(select.value));
            cell.append(select);
        }
        if (widget.type === 'wind' || (widget.type === 'gauge' &&
            ['wind_angle', 'true_wind_angle'].includes(widget.item)))
            values.push('true_wind_angle');
        if (widget.type === 'history' || widget.type === 'stats') {
            if (widget.type === 'stats') cell.classList.add('stats');
            histories.push(widget.item + '/' + widget.range);
            const button = document.createElement('button');
            button.className = 'history-range';
            button.textContent = widget.range;
            button.disabled = app.saving;
            button.setAttribute('aria-label',
                                'History range: ' + (widget.label || app.metas.get(widget.item).label));
            button.onclick = () => openRange(page().id, id);
            cell.append(button);
        }
    }, app.editing, app.selected, (widget, width, height) => {
        const minimum = minimumTextSize(widget, app.metas.get(widget.item), width, height);
        const padding = app.editing ? 8 : 0;
        return {w:minimum.w && minimum.w + padding, h:minimum.h && minimum.h + padding};
    });
    if (histories.length && !historyImport)
        historyImport = import('./dashboard-history.js')
                            .then(m => {
                                historyDraw = m.drawHistory;
                                requestDraw();
                            })
                            .catch(e => {
                                historyImport = null;
                                toast('Could not load history renderer: ' + e.message);
                            });
    if (values.includes('ais') && !aisImport)
        aisImport = import('./dashboard-ais.js').then(m => { aisDraw=m.drawAis; requestDraw(); })
            .catch(e => { aisImport=null; toast('Could not load AIS renderer: '+e.message); });
    if (app.records.some(r=>['route','gps_wind'].includes(r.widget.type)) && !navigationImport)
        navigationImport=import('./dashboard-navigation.js').then(m=>{navigation=m;requestDraw();})
            .catch(e=>{navigationImport=null;toast('Could not load navigation renderer: '+e.message);});
    stream.subscribe(values, histories);
    app.editor?.properties();
    size();
}
async function load() {
    const response = await fetch('/api/dashboard', {cache : 'no-store'});
    if (!response.ok)
        throw new Error('Dashboard unavailable (' + response.status + ')');
    const data = await response.json();
    document.querySelectorAll('[data-service-hidden]').forEach(element => element.hidden = !!data.pypilot_service);
    app.config = data.config;
    app.builtinPages = new Map(Object.entries(data.builtin_pages || {}));
    for (const p of app.config.pages) if (!Object.hasOwn(p, 'builtin')) p.builtin = builtin(p);
    if (app.epoch !== data.epoch) app.selectionRevision = 0;
    if (data.page_selection) selectionChanged(data.page_selection);
    app.limits = data.limits;
    stream.maxConfigBytes = data.limits?.bytes || 32768;
    app.display = data.display;
    app.revision = data.revision;
    app.epoch = data.epoch;
    app.metas = new Map(data.measurements.map(m => [m.id, m]));
    render();
}
const stream = new DashboardStream(requestDraw, status => {
    $('connection').textContent = status;
    updatePageControls();
}, () => {
    if (app.editing)
        toast('Dashboard changed in another browser. Your edits are kept; reload before saving.');
    else
        load().catch(e => toast(e.message));
}, selectionChanged);
Object.assign(app, {$, page, root, render, size, toast, stream, clone, usedWidgets, requestDraw, builtin, updatePageControls});
window.addEventListener('mfd-theme-change', requestDraw);
function changePage(id) {
    if (app.saving || app.selectionBusy) { updatePageControls(); return; }
    app.pageId = id;
    app.selected = null;
    if (app.editing)
        app.editor.ensureAspect();
    render();
}
function stepPage(delta) {
    if (!app.config)
        return;
    const pages = orderedPages().map(entry => entry.page), index = pages.indexOf(page());
    for (let offset=1; offset<=pages.length; offset++) {
        const next = pages[(index + delta*offset + pages.length) % pages.length];
        if (enabled(next)) { if (next.id !== page().id) changePage(next.id); return; }
    }
}
for (const [id, delta] of [[ 'previous', -1 ], [ 'next', 1 ]])
    $(id).onclick = () => stepPage(delta);
document.addEventListener('keydown', event => {
    if (!['ArrowLeft', 'ArrowRight'].includes(event.key) || event.defaultPrevented ||
        event.isComposing || event.altKey || event.ctrlKey || event.metaKey || event.shiftKey ||
        !app.config || app.editing || document.querySelector('dialog[open]')) return;
    const target = event.target;
    if (target instanceof Element && (target.isContentEditable || target.closest('input,textarea,select')))
        return;
    const delta = event.key === 'ArrowLeft' ? -1 : 1;
    if ($(delta < 0 ? 'previous' : 'next').disabled) return;
    event.preventDefault();
    stepPage(delta);
});
$('page-select').onchange = () => changePage($('page-select').value);
async function changeSelection(op, fields) {
    if (app.editing || app.saving || app.selectionBusy) return;
    app.selectionBusy = true;
    app.pendingEnabled = op === 'set_enabled' ? fields : null;
    updatePageControls();
    try {
        await stream.pageSelection(op, fields);
        if (op === 'auto_enable') toast('Enabled '+app.config.pages.filter(enabled).length+' pages with available data');
    } catch (error) { toast(error.message); }
    finally { app.selectionBusy = false; app.pendingEnabled = null; updatePageControls(); }
}
$('page-enabled').onchange = () => changeSelection('set_enabled', {id:page().id, enabled:$('page-enabled').checked});
$('auto-enable').onclick = () => changeSelection('auto_enable');
let rangeTarget;
function openRange(pageId, widgetId) {
    if (app.saving)
        return;
    rangeTarget = {pageId, widgetId};
    const widget = app.config.pages.find(p => p.id === pageId).widgets[widgetId];
    $('range-form').querySelectorAll('.range-choices button').forEach(button => {
        button.classList.toggle('primary', button.value === widget.range);
        button.setAttribute('aria-pressed', String(button.value === widget.range));
    });
    $('range-dialog').showModal();
}
$('range-form').onsubmit = async event => {
    const range = event.submitter?.value;
    if (!['5m', '1h', '1d', '1m', '1y'].includes(range))
        return;
    const {pageId, widgetId} = rangeTarget;
    await setRange(pageId,widgetId,'range',range);
};
async function setRange(pageId,widgetId,field,range) {
    if (app.saving) return;
    const widget = app.config.pages.find(p => p.id === pageId).widgets[widgetId];
    if (widget[field] === range)
        return;
    if (app.editing) {
        widget[field] = range;
        render();
        return;
    }
    // A viewing change saves just this choice in the shared layout. Keep the
    // displayed layout intact if disconnected or another editor saved first.
    const config = clone(app.config);
    config.pages.find(p => p.id === pageId).widgets[widgetId][field] = range;
    app.saving = true;
    $('edit').disabled = true;
    document.querySelectorAll('.history-range,.ais-range').forEach(button => button.disabled = true);
    try {
        app.revision = await stream.save(config, app.revision, app.epoch);
        app.config = config;
    } catch (error) {
        toast(error.message);
    } finally {
        app.saving = false;
        $('edit').disabled = false;
        render();
    }
}
async function edit() {
    if (!app.config || app.editing || app.saving)
        return;
    try {
        if (!app.editor)
            app.editor = (await import('./dashboard-editor.js')).createEditor(app);
        app.editor.begin();
    } catch (e) {
        toast('Editor could not load: ' + e.message);
    }
}
$('edit').onclick = edit;
$('reveal').onclick = () => document.body.classList.add('chrome-open');
$('hide-chrome').onclick = () => document.body.classList.remove('chrome-open');
function fullscreenChanged() {
    $('fullscreen').textContent = document.fullscreenElement ? 'Exit fullscreen' : 'Fullscreen';
    size();
}
if (document.fullscreenEnabled && document.documentElement.requestFullscreen) {
    $('fullscreen').hidden = false;
    $('fullscreen').onclick = async () => {
        try {
            if (document.fullscreenElement)
                await document.exitFullscreen();
            else {
                await document.documentElement.requestFullscreen({navigationUI : 'hide'});
                document.body.classList.remove('chrome-open');
            }
        } catch {
            toast('This browser could not switch fullscreen mode.');
        }
    };
    document.addEventListener('fullscreenchange', fullscreenChanged);
}
let touch, hold;
let suppressClickUntil = 0;
// A swipe or hold may put a different control underneath the finger. Do not
// let the browser's subsequent mouse/click events activate that control.
document.addEventListener('pointerdown', () => suppressClickUntil = 0, true);
for (const type of ['mousedown', 'click'])
    document.addEventListener(type, event => {
        if (performance.now() >= suppressClickUntil)
            return;
        event.preventDefault();
        event.stopImmediatePropagation();
        if (type === 'click')
            suppressClickUntil = 0;
    }, true);
$('stage').addEventListener('pointerdown', e => {
    if (app.editing || e.button !== 0 || e.target.closest('button,select,input,a'))
        return;
    clearTimeout(hold);
    if (!e.isPrimary) {
        touch = null;
        return;
    }
    touch = {x : e.clientX, y : e.clientY, pointer : e.pointerId};
    $('stage').setPointerCapture(e.pointerId);
    if (e.pointerType !== 'mouse')
        hold = setTimeout(() => {
            hold = null;
            touch = null;
            suppressClickUntil = performance.now() + 800;
            edit();
        }, 650);
});
$('stage').addEventListener('pointermove', e => {
    if (!touch || e.pointerId !== touch.pointer)
        return;
    const dx = e.clientX - touch.x, dy = e.clientY - touch.y;
    if (Math.hypot(dx, dy) > 10)
        clearTimeout(hold);
    if (touch.y < 90 && dy > 55 && Math.abs(dx) < 60) {
        suppressClickUntil = performance.now() + 800;
        document.body.classList.add('chrome-open');
        touch = null;
    }
});
window.addEventListener('pointerup', e => {
    clearTimeout(hold);
    const gesture = touch;
    touch = null;
    if (!gesture || e.pointerId !== gesture.pointer || app.editing)
        return;
    const dx = e.clientX - gesture.x, dy = e.clientY - gesture.y;
    const threshold = Math.max(50, Math.min(100, $('stage').clientWidth * .15));
    if (Math.abs(dx) >= threshold && Math.abs(dx) > Math.abs(dy) * 1.5) {
        suppressClickUntil = performance.now() + 800;
        stepPage(dx < 0 ? 1 : -1);
    }
});
for (const event of ['pointercancel', 'lostpointercapture'])
    $('stage').addEventListener(event, () => {
        clearTimeout(hold);
        touch = null;
    });
new ResizeObserver(size).observe($('workspace'));
setInterval(() => {
    if (!document.hidden && app.records.some(r => r.widget.type === 'history' || r.widget.type === 'stats'))
        requestDraw();
}, 1000);
document.addEventListener('visibilitychange', requestDraw);
window.addEventListener('beforeunload', e => {
    if (app.editing) {
        e.preventDefault();
        e.returnValue = '';
    }
});
load().catch(e => toast(e.message));
