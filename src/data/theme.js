/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
(() => {
    // Keep the existing dashboard preference when applying it to every page.
    const key = 'dashboard.theme';
    const colors = {dark : '#101719', day : '#dce5e6', night : '#080000'};
    function apply(theme) {
        if (!Object.hasOwn(colors, theme))
            theme = 'dark';
        document.documentElement.dataset.theme = theme;
        document.querySelectorAll('[data-theme-control]').forEach(select => select.value = theme);
        let meta = document.querySelector('meta[name="theme-color"]');
        if (!meta) {
            meta = document.createElement('meta');
            meta.name = 'theme-color';
            document.head.append(meta);
        }
        meta.content = colors[theme];
        window.dispatchEvent(new CustomEvent('mfd-theme-change', {detail : theme}));
    }
    let saved = 'dark';
    try {
        saved = localStorage.getItem(key) || saved;
    } catch {
    }
    apply(saved); // Run in <head> so a dark/night page never flashes white.
    document.addEventListener('DOMContentLoaded', () => {
        for (const select of document.querySelectorAll('[data-theme-control]')) {
            select.value = document.documentElement.dataset.theme;
            select.addEventListener('change', () => {
                apply(select.value);
                try {
                    localStorage.setItem(key, select.value);
                } catch {
                }
            });
        }
    });
    window.addEventListener('storage', event => {
        if (event.key === key || event.key === null)
            apply(event.newValue || 'dark');
    });
})();
