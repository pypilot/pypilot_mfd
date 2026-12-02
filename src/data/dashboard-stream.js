/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
export class DashboardStream {
    constructor(changed, status, configChanged, selectionChanged = () => {}) {
        this.changed = changed;
        this.status = status;
        this.configChanged = configChanged;
        this.selectionChanged = selectionChanged;
        this.values = new Map();
        this.histories = new Map();
        this.ais = null;
        this.maxConfigBytes = 32768;
        this.valueIds = [];
        this.historyIds = [];
        this.precision = {};
        this.generation = 0;
        this.attempt = 0;
        this.connect();
    }
    connect() {
        this.status('Connecting…');
        const ws = this.ws = new WebSocket((location.protocol === 'https:' ? 'wss://' : 'ws://') +
                                           location.host + '/ws_dashboard');
        let lastMessage = performance.now(), lastWall = Date.now(), timer, pingSent = false;
        // Some platforms pause the monotonic clock during device sleep.
        const silence = () => Math.max(performance.now() - lastMessage, Date.now() - lastWall);
        const disconnect = status => {
            if (this.ws !== ws) return;
            clearTimeout(timer);
            this.ws = null;
            this.ready = false;
            this.generation++;
            this.status(status);
            if (this.pendingSave) {
                this.pendingSave.reject(new Error('Connection lost before save confirmation'));
                this.pendingSave = null;
            }
            if (this.pendingSelection) {
                this.pendingSelection.reject(new Error('Connection lost before page selection was confirmed'));
                this.pendingSelection = null;
            }
            this.values.clear();
            this.histories.clear();
            this.ais = null;
            this.changed();
            ws.close();
            setTimeout(() => this.connect(), Math.min(10000, 500 * 2 ** this.attempt++));
        };
        const check = () => {
            if (this.ws !== ws) return;
            clearTimeout(timer);
            const quiet = silence();
            if (quiet >= 5000) return disconnect('Connection timed out');
            if (quiet >= 2000 && this.ready && !pingSent) {
                ws.send(JSON.stringify({op:'ping'}));
                pingSent = true;
            }
            timer = setTimeout(check, (quiet < 2000 ? 2000 : 5000) - quiet);
        };
        this.checkConnection = check;
        timer = setTimeout(check, 2000);
        ws.onmessage = e => {
            if (this.ws !== ws) return;
            if (silence() >= 5000) return disconnect('Connection timed out');
            try {
                const message = JSON.parse(e.data);
                if (!message || typeof message !== 'object' || Array.isArray(message))
                    throw new Error('Expected a dashboard message');
                lastMessage = performance.now();
                lastWall = Date.now();
                if (pingSent) {
                    pingSent = false;
                    check();
                }
                if (!message.pong) this.message(message);
            } catch (error) {
                this.status('Invalid server response');
                console.error(error);
            }
        };
        ws.onclose = ws.onerror = () => disconnect('Disconnected');
    }
    subscribe(values, histories, precision = {}, force = false) {
        const v = [...new Set(values) ].sort(), h = [...new Set(histories) ].sort();
        const digits = Object.fromEntries(v.filter(id => Object.hasOwn(precision,id)).map(id => [id,precision[id]]));
        if (!force && JSON.stringify([v,h,digits]) === JSON.stringify([this.valueIds,this.historyIds,this.precision]))
            return;
        this.valueIds = v;
        this.historyIds = h;
        this.precision = digits;
        if (!v.includes('ais') || force) this.ais = null;
        if (!this.ready)
            return;
        this.generation++;
        for (const key of this.histories.keys())
            if (!h.includes(key))
                this.histories.delete(key);
        for (const key of h)
            this.histories.set(key, {loading : true, pending : [], data : [], error : 'Loading…'});
        this.ws.send(JSON.stringify({op : 'subscribe', values : v, histories : h, precision : digits}));
    }
    message(m) {
        if (m.hello) {
            const restarted = this.epoch && this.epoch !== m.epoch;
            this.ready = true;
            this.epoch = m.epoch;
            this.attempt = 0;
            this.status('Connected');
            this.subscribe(this.valueIds, this.historyIds, this.precision, true);
            this.selectionChanged(null);
            if (restarted)
                this.configChanged();
            return;
        }
        if (m.error) {
            this.status(m.error);
            if (this.pendingSave) {
                this.pendingSave.reject(new Error(m.error));
                this.pendingSave = null;
            }
            if (this.pendingSelection) {
                this.pendingSelection.reject(new Error(m.error));
                this.pendingSelection = null;
            }
            return;
        }
        if (m.page_selection) this.selectionChanged(m.page_selection);
        if (m.selection_saved) {
            this.status('Connected');
            if (this.pendingSelection) {
                this.pendingSelection.resolve(m.page_selection);
                this.pendingSelection = null;
            }
            return;
        }
        if (m.subscribed) {
            for (const key of this.historyIds)
                this.fetchHistory(key);
            return;
        }
        if (m.saved) {
            if (this.pendingSave) {
                this.pendingSave.resolve(m.revision);
                this.pendingSave = null;
            }
            return;
        }
        if (m.config_changed)
            this.configChanged(m.config_changed);
        if (m.values)
            for (const [id, value] of Object.entries(m.values))
                this.values.set(id, value);
        if (m.histories)
            for (const update of m.histories)
                this.apply(update);
        if (m.ais && this.valueIds.includes('ais')) {
            if (m.ais.reset || !this.ais) this.ais = {targets:new Map(), tracks:new Map()};
            if (m.ais.own) this.ais.own = m.ais.own;
            for (const id of m.ais.removed || []) {
                this.ais.targets.delete(id);
                this.ais.tracks.delete(id);
            }
            for (const target of m.ais.targets || []) this.ais.targets.set(target.mmsi, target);
            for (const update of m.ais.tracks || []) {
                let points = update.reset ? [] : this.ais.tracks.get(update.mmsi) || [];
                points = update.first === null ? [] : points.filter(point => point[0] >= update.first);
                for (const point of update.points || [])
                    if (!points.length || point[0] > points[points.length-1][0]) points.push(point);
                this.ais.tracks.set(update.mmsi, points);
            }
            this.ais.total = m.ais.total;
            this.ais.truncated = m.ais.truncated;
        }
        this.changed();
    }
    async fetchHistory(key) {
        const generation = this.generation, state = this.histories.get(key);
        if (!state)
            return;
        if (state.fetching)
            return;
        state.fetching = true;
        state.loading = true;
        const [item, range] = key.split('/');
        try {
            const response =
                await fetch('/api/history?item=' + encodeURIComponent(item) + '&range=' + range,
                            {cache : 'no-store', signal : AbortSignal.timeout(10000)});
            if (!response.ok)
                throw new Error('History unavailable (' + response.status + ')');
            const data = await response.json();
            if (generation !== this.generation || this.histories.get(key) !== state)
                return;
            if (data.epoch !== this.epoch)
                throw new Error('Server restarted');
            const pending = state.pending;
            Object.assign(state, data, {
                pending : [],
                loading : false,
                fetching : false,
                error : '',
                received : performance.now()
            });
            for (const update of pending)
                this.apply(update);
            this.changed();
        } catch (error) {
            if (generation !== this.generation)
                return;
            state.error = error.message;
            state.fetching = false;
            state.pending = [];
            this.changed();
            setTimeout(() => {
                if (generation === this.generation)
                    this.fetchHistory(key);
            }, 2000);
        }
    }
    apply(update) {
        const state = this.histories.get(update.key);
        if (!state)
            return;
        if (state.loading) {
            if (state.pending.length < 64)
                state.pending.push(update);
            else
                state.pending = [ {key : update.key, reset : true} ];
            return;
        }
        if (update.revision && update.revision <= state.revision)
            return;
        if (update.reset || update.base !== state.revision) {
            this.fetchHistory(update.key);
            return;
        }
        if (update.drop)
            state.data.splice(0, update.drop);
        if (update.append)
            state.data.push(...update.append);
        for (const field of ['revision', 'now', 'high', 'low'])
            if (field in update)
                state[field] = update[field];
        state.received = performance.now();
    }
    save(config, revision, epoch) {
        if (!this.ready)
            return Promise.reject(new Error('Connect to the MFD before saving'));
        if (this.pendingSave || this.pendingSelection)
            return Promise.reject(new Error('Save already in progress'));
        const message = JSON.stringify({op : 'save', revision, epoch, config}, function(key, value) {
            // Null cells are positional. Empty labels and null object fields
            // instead use their defaults and need no storage or bandwidth.
            if ((value === null && !Array.isArray(this)) || (key === 'label' && value === '') ||
                (key === 'fill' && value === false)) return undefined;
            return value;
        });
        if (new TextEncoder().encode(message).length > this.maxConfigBytes)
            return Promise.reject(new Error('Dashboard exceeds the '+Math.floor(this.maxConfigBytes/1024)+' KB configuration limit'));
        return new Promise((resolve, reject) => {
            this.pendingSave = {resolve, reject};
            this.ws.send(message);
            setTimeout(() => {
                if (this.pendingSave?.resolve === resolve) {
                    this.pendingSave = null;
                    reject(new Error('Save confirmation timed out'));
                }
            }, 10000);
        });
    }
    pageSelection(op, fields = {}) {
        if (!this.ready) return Promise.reject(new Error('Connect to the MFD before changing pages'));
        if (this.pendingSave || this.pendingSelection) return Promise.reject(new Error('A change is already in progress'));
        return new Promise((resolve, reject) => {
            this.pendingSelection = {resolve, reject};
            this.ws.send(JSON.stringify({op, epoch:this.epoch, ...fields}));
            setTimeout(() => {
                if (this.pendingSelection?.resolve === resolve) {
                    this.pendingSelection = null;
                    reject(new Error('Page selection confirmation timed out'));
                }
            }, 10000);
        });
    }
}
