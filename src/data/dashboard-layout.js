/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
export const aspects = {
    portrait : .66,
    square : 1.1,
    landscape : 1.6
};
export const clone = value => JSON.parse(JSON.stringify(value));
export function aspectFor(width, height) {
    const r = width / Math.max(height, 1);
    return r <= .7 ? 'portrait' : r >= 1.4 ? 'landscape' : 'square';
}
export const widgetId = node => typeof node === 'string' ? node : node?.widget;
export const isGrid = node => !!node && Array.isArray(node.cells);
export const defaultExpanding = widget => widget.type === 'pypilot'
    ? ['pypilot_heading','pypilot_command'].includes(widget.item) : !['numeric', 'stats'].includes(widget.type);
export function usedWidgets(node, out = new Set()) {
    if (widgetId(node))
        out.add(widgetId(node));
    else if (isGrid(node))
        node.cells.forEach(c => usedWidgets(c, out));
    return out;
}
export function at(root, path) { return path.reduce((node, index) => node.cells[index], root); }
export function replace(root, path, value) {
    if (!path.length)
        return value;
    at(root, path.slice(0, -1)).cells[path.at(-1)] = value;
    return root;
}
export function swap(root, a, b) {
    if (!a.length || !b.length || a.join('.') === b.join('.'))
        return false;
    const prefix = (x, y) => x.length < y.length && x.every((v, i) => y[i] === v);
    if (prefix(a, b) || prefix(b, a))
        return false;
    const x = at(root, a), y = at(root, b);
    replace(root, a, y);
    replace(root, b, x);
    return true;
}
export function rearrange(node, ratio) {
    if (!isGrid(node))
        return node;
    const items = node.cells.filter(Boolean), n = Math.max(1, items.length);
    let cols = Math.max(Math.ceil(n / 12), Math.min(12, Math.round(Math.sqrt(n * ratio))));
    // Padding the last row must also respect the server's 64-cell limit.
    if (Math.ceil(n / cols) * cols > 64)
        cols = 8;
    const rows = Math.ceil(n / cols);
    return {
        ...node,
        rows,
        cols,
        cells : Array.from({length : rows * cols},
                           (_, i) => i < items.length ? rearrange(items[i], ratio * rows / cols) : null)
    };
}
export function rootFor(page, aspect) {
    return page.layouts[aspect] || Object.entries(page.layouts).find(([key]) => Object.hasOwn(aspects, key))?.[1];
}
// Match page::fit: discover sizes, redistribute spare space, then prepare
// drawing bounds. Square instruments keep a rectangular allocation and draw
// a centered square inside it. Keep the native integer arithmetic.
// The browser may supply intrinsic text sizes: reserve readable compact fields
// before fitting gauges. Without them this retains the native pixel geometry.
export function fitLayout(root, widgets, width, height, minimumSize = null) {
    width = Math.trunc(width); height = Math.trunc(height);
    function make(node) {
        const id = widgetId(node), widget = id ? widgets[id] : null;
        const options = widget ? {...widget, ...(typeof node === 'object' ? node : {})} : node || {};
        const d = {x: 0, y: 0, w: Math.trunc(width * (options.width || 0)),
                   h: Math.trunc(height * (options.height || 0)),
                   expanding: options.fill ?? (widget ? defaultExpanding(widget) : isGrid(node)),
                   widget: id, empty: !node};
        if (isGrid(node)) {
            d.rows = node.rows; d.cols = node.cols;
            d.cells = node.cells.map(make);
        } else if (widget)
            d.square = ['wind', 'gauge', 'heel', 'route', 'gps_wind'].includes(widget.type);
        if (minimumSize) {
            const minimum = widget ? minimumSize(widget) : {};
            d.minW = d.w || Math.ceil(minimum.w || 0);
            d.minH = d.h || Math.ceil(minimum.h || 0);
            if (d.cells) {
                const rows = Array(d.rows).fill(0), cols = Array(d.cols).fill(0);
                d.cells.forEach((c, i) => {
                    rows[Math.trunc(i / d.cols)] = Math.max(rows[Math.trunc(i / d.cols)], c.minH);
                    cols[i % d.cols] = Math.max(cols[i % d.cols], c.minW);
                });
                if (!d.w) d.minW = cols.reduce((a, b) => a+b, 0);
                if (!d.h) d.minH = rows.reduce((a, b) => a+b, 0);
            }
        }
        return d;
    }
    function allocate(sizes, minima, expanding, total) {
        let remaining = Math.max(0, total - sizes.reduce((a, b) => a+b, 0));
        const automatic = sizes.flatMap((size, i) => size ? [] : [i]);
        const needed = automatic.map(i => Math.max(minima[i], expanding[i] ? 0 : 10));
        const sum = needed.reduce((a, b) => a+b, 0), scale = sum > remaining ? remaining/sum : 1;
        const minimum = new Map(automatic.map((i, n) => [i, Math.floor(needed[n]*scale)]));
        let flexible = [];
        for (const i of automatic) {
            minima[i] = minimum.get(i);
            if (expanding[i]) flexible.push(i);
            else { sizes[i] = minimum.get(i); remaining -= sizes[i]; }
        }
        // Keep the native equal shares, giving a larger minimum its space first.
        while (flexible.length) {
            const share = Math.trunc(remaining / flexible.length);
            const constrained = flexible.filter(i => minimum.get(i) > share);
            if (!constrained.length) {
                for (const i of flexible) sizes[i] = share;
                break;
            }
            for (const i of constrained) { sizes[i] = minimum.get(i); remaining -= sizes[i]; }
            flexible = flexible.filter(i => !constrained.includes(i));
        }
    }
    function expand(d) {
        if (!d.cells) {
            if (d.empty) d.w = d.h = 0;
            else if (d.square) d.w = d.h = Math.min(d.w, d.h);
            return;
        }
        if (!d.w || !d.h) return;
        const {rows, cols, cells} = d;
        const rh = Array(rows).fill(0), cw = Array(cols).fill(0), ce = Array(cols).fill(false);
        const re = Array(rows).fill(false), minH = Array(rows).fill(0), minW = Array(cols).fill(0);
        let remainingHeight = d.h, remainingRows = 0;
        for (let i = 0; i < rows; i++) {
            let expanding = false;
            for (let j = 0; j < cols; j++) {
                const c = cells[i * cols + j];
                rh[i] = Math.max(rh[i], c.h); cw[j] = Math.max(cw[j], c.w);
                if (c.expanding) { expanding = true; ce[j] = true; }
                minH[i] = Math.max(minH[i], c.minH || 0);
                minW[j] = Math.max(minW[j], c.minW || 0);
            }
            re[i] = expanding;
            if (!minimumSize && !rh[i]) {
                if (!expanding) rh[i] = 10;
                else remainingRows++;
            }
            remainingHeight -= rh[i];
        }
        if (minimumSize) allocate(rh, minH, re, d.h);
        else if (remainingRows)
            for (let i = 0; i < rows; i++)
                if (!rh[i]) rh[i] = Math.trunc(remainingHeight / remainingRows);
        let remainingWidth = d.w, remainingCols = 0;
        for (let j = 0; j < cols; j++) {
            if (!minimumSize && !cw[j]) {
                if (!ce[j]) cw[j] = 10;
                else remainingCols++;
            }
            remainingWidth -= cw[j];
        }
        if (minimumSize) allocate(cw, minW, ce, d.w);
        else if (remainingCols)
            for (let j = 0; j < cols; j++)
                if (!cw[j]) cw[j] = Math.trunc(remainingWidth / remainingCols);
        cells.forEach((c, i) => {
            if (c.expanding) {
                if (!c.w) c.w = cw[i % cols];
                if (!c.h) c.h = rh[Math.trunc(i / cols)];
                expand(c);
            }
        });
        rh.fill(0); cw.fill(0);
        cells.forEach((c, i) => {
            const row = Math.trunc(i / cols), col = i % cols;
            rh[row] = Math.max(rh[row], c.h); cw[col] = Math.max(cw[col], c.w);
        });
        if (minimumSize) {
            // A fitted square must not shrink a shared track below the needs
            // of compact siblings that are fitted in the second pass.
            for (let i = 0; i < rows; i++) if (rh[i]) rh[i] = Math.max(rh[i], minH[i]);
            for (let j = 0; j < cols; j++) if (cw[j]) cw[j] = Math.max(cw[j], minW[j]);
        }
        remainingWidth = d.w; remainingCols = cols;
        for (const w of cw) if (w) { remainingWidth -= w; remainingCols--; }
        if (remainingCols) {
            if (minimumSize) allocate(cw, minW, Array(cols).fill(true), d.w);
            else for (let j = 0; j < cols; j++)
                if (!cw[j]) cw[j] = Math.trunc(remainingWidth / remainingCols);
        } else d.w -= remainingWidth;
        remainingHeight = d.h; remainingRows = rows;
        for (const h of rh) if (h) { remainingHeight -= h; remainingRows--; }
        if (remainingRows) {
            if (minimumSize) allocate(rh, minH, Array(rows).fill(true), d.h);
            else for (let i = 0; i < rows; i++)
                if (!rh[i]) rh[i] = Math.trunc(remainingHeight / remainingRows);
        } else d.h -= remainingHeight;
        const widthRounding = Math.max(0, d.w - cw.reduce((a, b) => a+b, 0));
        const heightRounding = Math.max(0, d.h - rh.reduce((a, b) => a+b, 0));
        for (let i = 0; i < rows; i++) {
            for (let j = 0; j < cols; j++) {
                const c = cells[i * cols + j];
                if (!c.w) c.w = cw[j];
                if (!c.h) c.h = rh[i];
                expand(c);
            }
        }
        rh.fill(0); cw.fill(0);
        cells.forEach((c, i) => {
            rh[Math.trunc(i / cols)] = Math.max(rh[Math.trunc(i / cols)], c.h);
            cw[i % cols] = Math.max(cw[i % cols], c.w);
        });
        d.w = widthRounding + cw.reduce((a, b) => a+(b || 10), 0);
        d.h = heightRounding + rh.reduce((a, b) => a+(b || 10), 0);
    }
    function distribute(sizes, expanding, available) {
        const extra = available - sizes.reduce((a, b) => a+b, 0);
        if (extra <= 0 || !sizes.length) return;
        let eligible = expanding.flatMap((grow, i) => grow ? [i] : []);
        if (!eligible.length) eligible = sizes.map((_, i) => i);
        const share = Math.trunc(extra / eligible.length);
        let remainder = extra % eligible.length;
        for (const i of eligible) {
            sizes[i] += share + (remainder > 0 ? 1 : 0);
            if (remainder) remainder--;
        }
    }
    function redistribute(d) {
        if (!d.cells) return;
        const {rows, cols, cells} = d;
        const rh = Array(rows).fill(0), cw = Array(cols).fill(0);
        const re = Array(rows).fill(false), ce = Array(cols).fill(false);
        cells.forEach((c, i) => {
            const row = Math.trunc(i / cols), col = i % cols;
            rh[row] = Math.max(rh[row], c.h); cw[col] = Math.max(cw[col], c.w);
            re[row] ||= c.expanding; ce[col] ||= c.expanding;
        });
        for (let i=0; i<rows; i++) if (!rh[i]) rh[i]=10;
        for (let i=0; i<cols; i++) if (!cw[i]) cw[i]=10;
        distribute(rh, re, d.h); distribute(cw, ce, d.w);
        let y = d.y;
        for (let row = 0; row < rows; row++) {
            let x = d.x;
            for (let col = 0; col < cols; col++) {
                const c = cells[row * cols + col];
                Object.assign(c, {x, y, w:cw[col], h:rh[row]});
                redistribute(c);
                x += cw[col];
            }
            y += rh[row];
        }
    }
    function fit(d) {
        if (d.cells) d.cells.forEach(fit);
        else if (d.square) {
            const side = Math.min(d.w, d.h);
            d.content = {x:d.x + Math.trunc((d.w-side)/2), y:d.y + Math.trunc((d.h-side)/2),
                         w:side, h:side};
        }
    }
    const tree = make(root);
    if (!tree.w) tree.w = width;
    if (!tree.h) tree.h = height;
    const availableWidth = tree.w, availableHeight = tree.h;
    expand(tree);
    tree.w = availableWidth; tree.h = availableHeight;
    redistribute(tree);
    fit(tree);
    return tree;
}

export function mountGrid(root, widgets, parent, onWidget, editing = false, selected = null, minimumSize = null) {
    function mount(node, parent, path) {
        const grid = document.createElement('div');
        grid.className = 'grid'; grid.dataset.path = path.join('.');
        if (editing) {
            const handle = document.createElement('div');
            handle.className = 'grid-handle'; handle.dataset.path = path.join('.');
            // Nested grids can share a top-left corner. Keep their handles
            // separately reachable without changing any fitting dimensions.
            handle.style.left = path.length * 36 + 'px';
            handle.textContent = node.rows + ' × ' + node.cols;
            grid.append(handle);
        }
        if (editing && selected === path.join('.')) grid.classList.add('selected');
        const children = node.cells.map((node, i) => {
            const p = path.concat(i), cell = document.createElement('div'), id = widgetId(node);
            cell.className = 'cell'; cell.dataset.path = p.join('.');
            if (editing && selected === p.join('.')) cell.classList.add('selected');
            let nested;
            if (id && widgets[id]) { cell.dataset.widget = id; onWidget(cell, id, widgets[id]); }
            else if (isGrid(node)) nested = mount(node, cell, p);
            else cell.classList.add('empty');
            grid.append(cell);
            return {cell, nested};
        });
        parent.append(grid);
        return {grid, children};
    }
    const dom = mount(root, parent, []);
    function position(element, d, x = 0, y = 0) {
        Object.assign(element.style, {left: d.x-x+'px', top: d.y-y+'px',
            width: Math.max(0, d.w)+'px', height: Math.max(0, d.h)+'px'});
    }
    function update(dom, d, nested = false) {
        position(dom.grid, d, nested ? d.x : 0, nested ? d.y : 0);
        dom.children.forEach(({cell, nested}, i) => {
            const child = d.cells[i];
            position(cell, child, d.x, d.y);
            if (nested) update(nested, child, true);
            else if (child.content) {
                // The editable cell owns the whole allocation; only the canvas
                // is square. Keep the existing editor padding inside that square.
                const canvas = cell.querySelector('canvas.widget'), pad = editing ? 4 : 0;
                if (canvas) Object.assign(canvas.style, {
                    position:'absolute', left:child.content.x-child.x+pad+'px',
                    top:child.content.y-child.y+pad+'px',
                    width:Math.max(0,child.content.w-2*pad)+'px',
                    height:Math.max(0,child.content.h-2*pad)+'px'
                });
            }
        });
    }
    return () => {
        const width = parent.clientWidth, height = parent.clientHeight;
        const tree = fitLayout(root, widgets, width, height,
                              minimumSize && (widget => minimumSize(widget, width, height)));
        update(dom, tree);
        return tree;
    };
}
