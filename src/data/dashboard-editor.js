/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
import {aspects, clone, at, replace, swap, rearrange, usedWidgets, widgetId, isGrid} from './dashboard-layout.js';
import {textColorRole} from './dashboard-widgets.js';
export function createEditor(app) {
    const {$, page, root, render, toast} = app;
    const colorRoles=getComputedStyle(document.documentElement).getPropertyValue('--mfd-text-roles').trim().split(/\s+/).filter(Boolean);
    if(colorRoles.length)$('widget-text-color').replaceChildren(...colorRoles.map(name =>
        new Option(name==='text'?'Default text':name.replaceAll('_',' ').replace(/^./,c=>c.toUpperCase()),name)));
    let original, originalPageId, selectedWidget = null, drag = null, creatingPage = false, templatesPromise, pageDialogGeneration = 0;
    const path = () =>
        app.selected === null ? null : app.selected.split('.').filter(Boolean).map(Number);
    const selected = () => path() === null ? null : at(root(), path());
    function ensureAspect() {
        if (!page().layouts[app.aspect])
            page().layouts[app.aspect] =
                rearrange(clone(Object.values(page().layouts)[0]), aspects[app.aspect]);
    }
    function properties() {
        if (!app.editing)
            return;
        const node = selected(), grid = isGrid(node), widget = widgetId(node),
              definition = widget ? page().widgets[widget] : null;
        $('selection-label').textContent =
            grid     ? 'Grid'
            : widget ? (definition.label || app.metas.get(definition.item).label)
                     : 'Select a cell or dotted grid border';
        document.querySelectorAll('.grid-property').forEach(e => e.hidden = !grid);
        if (grid) {
            $('rows').value = node.rows;
            $('cols').value = node.cols;
        }
        document.querySelectorAll('.size-property').forEach(e => e.hidden = !grid && !widget);
        if (grid || widget) {
            $('node-fill').checked = node.fill ?? false;
            for (const key of ['width', 'height']) {
                const value = node[key] ?? definition?.[key];
                $('node-' + key).value = value ? +(value * 100).toFixed(6) : '';
            }
        }
        $('widget-options').hidden = !widget;
        $('remove').disabled = !path()?.length || !node;
        $('restore-page').hidden = !app.builtin(page());
        $('delete-page').hidden = !!app.builtin(page());
        $('delete-page').disabled = app.config.pages.length <= 1;
        const used = usedWidgets(root()), available = $('available');
        available.replaceChildren(new Option('Place existing widget…', ''));
        for (const [id, w] of Object.entries(page().widgets))
            if (!used.has(id))
                available.add(new Option(w.label || app.metas.get(w.item).label, id));
        available.disabled = available.options.length === 1;
    }
    function begin() {
        original = clone(app.config);
        originalPageId = app.pageId;
        app.editing = true;
        app.selected = '';
        document.body.classList.add('editing');
        $('edit-tools').hidden = false;
        $('aspect').value = app.aspect;
        ensureAspect();
        render();
    }
    function end() {
        app.editing = false;
        app.selected = null;
        document.body.classList.remove('editing');
        $('edit-tools').hidden = true;
        render();
    }
    function put(node) {
        let p = path() || [], target = at(root(), p);
        if (isGrid(target)) {
            let index = target.cells.indexOf(null);
            if (index < 0) {
                if (target.rows === 12 || (target.rows + 1) * target.cols > 64) {
                    toast('This grid is full. Select another cell.');
                    return false;
                }
                index = target.cells.length;
                target.rows++;
                target.cells.push(...Array(target.cols).fill(null));
            }
            p = p.concat(index);
            target.cells[index] = node;
        } else if (target)
            page().layouts[app.aspect] =
                replace(root(), p, {rows : 1, cols : 2, cells : [ target, node ]});
        else
            page().layouts[app.aspect] = replace(root(), p, node);
        app.selected = p.join('.');
        render();
        return true;
    }
    $('cancel').onclick = () => {
        app.config = original;
        app.pageId = originalPageId;
        end();
    };
    $('save').onclick = async () => {
        if (app.saving) return;
        const controls = [...$('edit-tools').querySelectorAll('button,input,select')].map(element => [element, element.disabled]);
        controls.forEach(([element]) => element.disabled = true);
        app.saving = true;
        app.updatePageControls();
        try {
            app.revision = await app.stream.save(app.config, app.revision, app.epoch);
            end();
            toast('Dashboard saved');
        } catch (e) {
            toast(e.message);
        } finally {
            controls.forEach(([element, disabled]) => element.disabled = disabled);
            app.saving = false;
            render();
        }
    };
    $('aspect').onchange = () => {
        app.aspect = $('aspect').value;
        app.selected = '';
        ensureAspect();
        render();
    };
    $('rearrange').onclick = () => {
        if (confirm('Rearrange this aspect automatically? Other aspects will stay as they are.')) {
            page().layouts[app.aspect] = rearrange(root(), aspects[app.aspect]);
            app.selected = '';
            render();
        }
    };
    for (const id of ['rows', 'cols'])
        $(id).onchange = () => {
            const node = selected();
            if (!isGrid(node))
                return;
            const rows = Number($('rows').value), cols = Number($('cols').value);
            if (!Number.isInteger(rows) || !Number.isInteger(cols) || rows < 1 || cols < 1 ||
                rows > 12 || cols > 12 || rows * cols > 64) {
                toast('Use 1–12 rows and columns, with at most 64 cells.');
                properties();
                return;
            }
            const removed = node.cells.slice(rows * cols).filter(Boolean);
            if (removed.length &&
                !confirm(
                    'Shrinking this grid removes occupied cells from this aspect. Their widgets remain in Available. Continue?')) {
                properties();
                return;
            }
            node.cells = node.cells.slice(0, rows * cols);
            while (node.cells.length < rows * cols)
                node.cells.push(null);
            node.rows = rows;
            node.cols = cols;
            render();
        };
    for (const key of ['fill', 'width', 'height'])
        $('node-' + key).onchange = () => {
            let node = selected();
            if (!node) return;
            if (typeof node === 'string') {
                node = {widget: node};
                page().layouts[app.aspect] = replace(root(), path(), node);
            }
            if (key === 'fill') {
                if ($('node-fill').checked) node.fill = true;
                else delete node.fill;
            }
            else {
                const value = Number($('node-' + key).value);
                if (!value) delete node[key];
                else if (value > 0 && value <= 100) node[key] = value / 100;
                else { toast('Use a page percentage between 0 and 100, or leave blank for automatic.'); return; }
            }
            render();
        };
    function removeSelection() {
        const p = path(), node = selected();
        if (!p?.length || !node) return;
        const removed = usedWidgets(node);
        page().layouts[app.aspect] = replace(root(), p, null);
        const retained = new Set();
        for (const layout of Object.values(page().layouts)) usedWidgets(layout, retained);
        for (const id of removed) if (!retained.has(id)) delete page().widgets[id];
        app.selected = null;
        render();
    }
    $('remove').onclick = removeSelection;
    $('remove-widget').onclick = () => { $('widget-dialog').close(); removeSelection(); };
    $('available').onchange = () => {
        const id = $('available').value;
        if (id)
            put(id);
    };
    $('add-grid').onclick = () => put({rows : 1, cols : 2, cells : [ null, null ]});
    function renamePage() {
        creatingPage = false;
        pageDialogGeneration++;
        $('page-dialog-title').textContent = 'Page name';
        $('page-template-label').hidden = true;
        $('page-title').value = page().name;
        $('page-dialog').showModal();
        $('page-title').focus();
        $('page-title').select();
    }
    $('rename-page').onclick = renamePage;
    async function templates() {
        if (!templatesPromise) templatesPromise = fetch('/dashboard-presets.json').then(response => {
            if (!response.ok) throw new Error('Could not load built-in pages');
            return response.json();
        }).then(data => data.pages).catch(error => { templatesPromise = null; throw error; });
        return templatesPromise;
    }
    function restored(target, defaults) {
        const id = app.builtin(target), preset = defaults.find(p => p.id === id);
        if (!preset) throw new Error('Built-in page is unavailable');
        return {...clone(preset), id:target.id, builtin:id};
    }
    $('restore-page').onclick = async () => {
        if (!app.builtin(page()) || !confirm('Restore this built-in page’s name, widgets and layouts to their defaults? This undoes edits to this page. Save to keep the restoration.')) return;
        try {
            const target = page(), defaults = await templates();
            if (!app.editing || !app.config.pages.includes(target)) return;
            app.config.pages[app.config.pages.indexOf(target)] = restored(target, defaults);
            app.selected = '';
            render();
        } catch (error) { toast(error.message); }
    };
    $('restore-all').onclick = async () => {
        if (!confirm('Restore all built-in A–Z page names, widgets and layouts to their defaults? Custom pages and enabled selections are kept. Save to keep the restoration.')) return;
        try {
            const config = app.config, defaults = await templates();
            if (!app.editing || app.config !== config) return;
            const seen = new Set(app.config.pages.map(app.builtin));
            const pages = app.config.pages.map(p => app.builtin(p) ? restored(p, defaults) : p);
            for (const preset of defaults) if (!seen.has(preset.id)) pages.push({...clone(preset), builtin:preset.id});
            if (pages.length > (app.limits?.pages || 32)) throw new Error('Restoring all built-ins would exceed the page limit. Remove some custom pages first.');
            if (new Set(pages.map(p => p.id)).size !== pages.length) throw new Error('A custom page ID conflicts with a built-in page.');
            app.config.pages = pages;
            app.selected = '';
            render();
        } catch (error) { toast(error.message); }
    };
    $('delete-page').onclick = () => {
        if (app.builtin(page()) || app.config.pages.length <= 1) return;
        if (!confirm('Delete the custom page “'+page().name+'”? Save to keep the deletion.')) return;
        const index = app.config.pages.indexOf(page());
        app.config.pages.splice(index, 1);
        app.pageId = app.config.pages[Math.min(index, app.config.pages.length-1)].id;
        app.selected = '';
        render();
    };
    $('new-page').onclick = () => {
        if (app.config.pages.length >= (app.limits?.pages || 32)) {
            toast('Up to '+(app.limits?.pages || 32)+' pages are supported.');
            return;
        }
        creatingPage = true;
        pageDialogGeneration++;
        $('page-dialog-title').textContent = 'New custom page';
        $('page-template-label').hidden = false;
        $('page-template').value = '';
        $('page-title').value = 'New page '+(app.config.pages.length+1);
        $('page-dialog').showModal();
        $('page-title').focus();
        $('page-title').select();
    };
    $('page-form').onsubmit = async event => {
        if (event.submitter?.value !== 'apply') return;
        event.preventDefault();
        const generation = pageDialogGeneration, name = $('page-title').value.trim();
        if (!name) return;
        try {
            if (creatingPage) {
                let id;
                do { id = 'page_'+Date.now().toString(36)+'_'+Math.random().toString(36).slice(2,6); }
                while (app.config.pages.some(p => p.id === id));
                let next = {widgets:{}, layouts:{[app.aspect]:{rows:1, cols:1, cells:[null]}}};
                if ($('page-template').value) next = clone((await templates()).find(p => p.id === $('page-template').value));
                if (!app.editing || !$('page-dialog').open || generation !== pageDialogGeneration) return;
                Object.assign(next, {id, name, builtin:''});
                app.config.pages.push(next);
                app.pageId = id;
                app.selected = '';
            } else page().name = name;
            $('page-dialog').close();
            render();
        } catch (error) { toast(error.message); }
    };
    function fields(item) {
        const type = $('widget-type').value, current = item || $('widget-item').value;
        $('widget-item').replaceChildren();
        for (const m of app.metas.values())
            if (m.types ? m.types.includes(type) : ((!['history', 'stats'].includes(type) || m.history) && (type !== 'heel' || m.id === 'heel') &&
                ((type === 'ais') === (m.id === 'ais')) &&
                (type !== 'wind' || m.id === 'wind_angle')))
                $('widget-item').add(new Option(m.label, m.id));
        if ([...$('widget-item').options ].some(o => o.value === current))
            $('widget-item').value = current;
        $('history-options').hidden = !['history', 'stats'].includes(type);
        $('orientation-label').hidden = type !== 'history';
        $('ais-options').hidden = type !== 'ais';
        $('widget-label').parentElement.hidden = ['route','gps_wind'].includes(type);
        $('text-color-options').hidden = !['numeric','pypilot'].includes(type);
    }
    function widgetDialog(id = null) {
        if (!id && Object.keys(page().widgets).length >= 32) {
            toast('Up to 32 widget definitions per page. Reuse an available widget.');
            return;
        }
        selectedWidget = id;
        const w = id ? page().widgets[id] : {type : 'numeric', item : 'wind_speed'};
        $('dialog-title').textContent = id ? 'Widget settings' : 'Add widget';
        $('remove-widget').hidden = !id;
        $('widget-type').value = w.type;
        fields(w.item);
        $('widget-label').value = w.label || '';
        $('widget-text-color').value = textColorRole(w.text_color);
        $('widget-range').value = w.range || '5m';
        $('widget-orientation').value = w.orientation || 'horizontal';
        $('widget-ais-range').value = w.range_nm || 1;
        $('widget-dialog').showModal();
    }
    $('widget-type').onchange = () => fields();
    $('add-widget').onclick = () => widgetDialog();
    $('widget-options').onclick = () => widgetDialog(widgetId(selected()));
    $('widget-form').onsubmit = e => {
        if (e.submitter?.value !== 'apply')
            return;
        e.preventDefault();
        const w = {
            type : $('widget-type').value,
            item : $('widget-item').value
        };
        const label = $('widget-label').value.trim(), meta = app.metas.get(w.item);
        if (!$('widget-label').parentElement.hidden && label && label !== (meta.native_label || meta.label))
            w.label = label;
        if (!$('text-color-options').hidden && $('widget-text-color').value !== 'text')
            w.text_color = $('widget-text-color').value;
        // Preserve existing expansion/extension settings when editing the widget.
        if (selectedWidget)
            for (const key of ['width', 'height'])
                if (key in page().widgets[selectedWidget]) w[key] = page().widgets[selectedWidget][key];
        if (['history', 'stats'].includes(w.type)) {
            w.range = $('widget-range').value;
            if (w.type === 'history') w.orientation = $('widget-orientation').value;
        }
        if (w.type === 'ais') w.range_nm = Number($('widget-ais-range').value);
        let id = selectedWidget;
        if (!id) {
            let next = 0;
            do { id = 'w' + next++; } while (Object.hasOwn(page().widgets, id));
        }
        page().widgets[id] = w;
        if (selectedWidget)
            render();
        else if (!put(id)) {
            delete page().widgets[id];
            return;
        }
        $('widget-dialog').close();
    };
    function select(p) {
        app.selected = p;
        $('stage').querySelectorAll('.selected').forEach(e => e.classList.remove('selected'));
        // Select the grid itself when a handle was clicked; otherwise its cell.
        const matches = [...$('stage').querySelectorAll('[data-path]') ].filter(
            e => e.dataset.path === p && !e.classList.contains('grid-handle'));
        matches.at(-1)?.classList.add('selected');
        properties();
    }
    $('stage').addEventListener('pointerdown', e => {
        if (!app.editing || app.saving || e.button !== 0 || e.target.closest('button,select,input,a'))
            return;
        const target = e.target.closest('.grid-handle,.cell,.grid');
        if (!target)
            return;
        const p = target.dataset.path;
        select(p);
        drag = {
            p : p.split('.').filter(Boolean).map(Number),
            x : e.clientX,
            y : e.clientY,
            moved : false,
            pointer : e.pointerId
        };
        $('stage').setPointerCapture(e.pointerId);
        e.preventDefault();
    });
    $('stage').addEventListener('pointermove', e => {
        if (!drag)
            return;
        if (Math.hypot(e.clientX - drag.x, e.clientY - drag.y) > 6)
            drag.moved = true;
        if (!drag.moved)
            return;
        $('stage').classList.add('dragging');
        $('stage').querySelectorAll('.drop-target').forEach(c => c.classList.remove('drop-target'));
        document.elementFromPoint(e.clientX, e.clientY)?.closest('.cell')?.classList.add('drop-target');
    });
    function finish(e, cancel = false) {
        if (!drag)
            return;
        const d = drag;
        drag = null;
        $('stage').classList.remove('dragging');
        $('stage').querySelectorAll('.drop-target').forEach(c => c.classList.remove('drop-target'));
        if ($('stage').hasPointerCapture(d.pointer))
            $('stage').releasePointerCapture(d.pointer);
        if (!cancel && d.moved) {
            const cell = document.elementFromPoint(e.clientX, e.clientY)?.closest('.cell');
            if (cell && $('stage').contains(cell)) {
                const target = cell.dataset.path.split('.').map(Number);
                if (swap(root(), d.p, target)) {
                    app.selected = target.join('.');
                    render();
                }
            }
        }
    }
    $('stage').addEventListener('pointerup', e => finish(e));
    $('stage').addEventListener('pointercancel', e => finish(e, true));
    return {begin, ensureAspect, properties};
}
