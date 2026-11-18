/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
import {aspects, clone, at, replace, swap, rearrange, usedWidgets, widgetId, isGrid, defaultExpanding} from './dashboard-layout.js';
export function createEditor(app) {
    const {$, page, root, render, toast} = app;
    let original, selectedWidget = null, drag = null;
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
            $('node-fill').checked = node.fill ?? definition?.fill ?? (grid || defaultExpanding(definition));
            for (const key of ['width', 'height']) {
                const value = node[key] ?? definition?.[key];
                $('node-' + key).value = value ? +(value * 100).toFixed(6) : '';
            }
        }
        $('widget-options').hidden = !widget;
        $('remove').hidden = app.selected === null || app.selected === '';
        const used = usedWidgets(root()), available = $('available');
        available.replaceChildren(new Option('Place existing widget…', ''));
        for (const [id, w] of Object.entries(page().widgets))
            if (!used.has(id))
                available.add(new Option(w.label || app.metas.get(w.item).label, id));
        available.disabled = available.options.length === 1;
    }
    function begin() {
        original = clone(app.config);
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
        end();
    };
    $('save').onclick = async () => {
        const button = $('save');
        button.disabled = true;
        try {
            app.revision = await app.stream.save(app.config, app.revision, app.epoch);
            end();
            toast('Dashboard saved');
        } catch (e) {
            toast(e.message);
        } finally {
            button.disabled = false;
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
            if (key === 'fill') node.fill = $('node-fill').checked;
            else {
                const value = Number($('node-' + key).value);
                if (!value) delete node[key];
                else if (value > 0 && value <= 100) node[key] = value / 100;
                else { toast('Use a page percentage between 0 and 100, or leave blank for automatic.'); return; }
            }
            render();
        };
    $('remove').onclick = () => {
        const p = path();
        if (!p?.length)
            return;
        page().layouts[app.aspect] = replace(root(), p, null);
        render();
    };
    $('available').onchange = () => {
        const id = $('available').value;
        if (id)
            put(id);
    };
    $('add-grid').onclick = () => put({rows : 1, cols : 2, cells : [ null, null ]});
    function renamePage() {
        $('page-title').value = page().name;
        $('page-dialog').showModal();
        $('page-title').focus();
        $('page-title').select();
    }
    $('rename-page').onclick = renamePage;
    $('page-form').onsubmit = event => {
        if (event.submitter?.value !== 'apply')
            return;
        const name = $('page-title').value.trim();
        if (!name) {
            event.preventDefault();
            return;
        }
        page().name = name;
        render();
    };
    async function template() {
        const response = await fetch('/dashboard-presets.json');
        if (!response.ok) throw new Error('Could not load page templates');
        const presets = await response.json();
        return clone(presets.pages.find(p => p.id === $('page-template').value));
    }
    $('page-template').onchange = () => $('apply-template').disabled = !$('page-template').value;
    $('apply-template').onclick = async () => {
        try {
            const target = page(), preset = await template();
            target.widgets = preset.widgets;
            target.layouts = preset.layouts;
            app.selected = '';
            render();
            toast('Template loaded into this page. Save or Cancel to finish.');
        } catch (error) { toast(error.message); }
    };
    $('new-page').onclick = async () => {
        if (app.config.pages.length >= (app.limits?.pages || 8)) {
            toast('Up to '+(app.limits?.pages || 8)+' pages are supported.');
            return;
        }
        const id = 'page_' + Date.now().toString(36);
        let next = {id, name: 'New page ' + (app.config.pages.length + 1), widgets: {},
                    layouts: {[app.aspect]: {rows: 1, cols: 1, cells: [null]}}};
        if ($('page-template').value) {
            try {
                next = await template();
                next.id = id;
            } catch (error) { toast(error.message); return; }
        }
        app.config.pages.push(next);
        app.pageId = id;
        app.selected = '';
        render();
        renamePage();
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
    }
    function widgetDialog(id = null) {
        if (!id && Object.keys(page().widgets).length >= 32) {
            toast('Up to 32 widget definitions per page. Reuse an available widget.');
            return;
        }
        selectedWidget = id;
        const w = id ? page().widgets[id] : {type : 'numeric', item : 'wind_speed'};
        $('dialog-title').textContent = id ? 'Widget settings' : 'Add widget';
        $('widget-type').value = w.type;
        fields(w.item);
        $('widget-label').value = w.label || '';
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
        if (!$('widget-label').parentElement.hidden && $('widget-label').value.trim())
            w.label = $('widget-label').value.trim();
        // Preserve existing expansion/extension settings when editing the widget.
        if (selectedWidget)
            for (const key of ['fill', 'width', 'height'])
                if (key in page().widgets[selectedWidget]) w[key] = page().widgets[selectedWidget][key];
        if (['history', 'stats'].includes(w.type)) {
            w.range = $('widget-range').value;
            if (w.type === 'history') w.orientation = $('widget-orientation').value;
        }
        if (w.type === 'ais') w.range_nm = Number($('widget-ais-range').value);
        const id = selectedWidget || 'widget_' + Date.now().toString(36);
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
        if (!app.editing || e.button !== 0 || e.target.closest('button,select,input,a'))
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
