/*  Copyright (C) 2026 Sean D'Epagnier
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.  
*/

function gei(id) {
    return document.getElementById(id);
}

var canvas = gei('canvas');
const ctx = canvas ? canvas.getContext('2d') : null;

var websocket;
const networkOutputs = ['output_nmea_pypilot', 'output_nmea_signalk',
                        'output_nmea_tcp_client', 'output_nmea_tcp_server', 'output_signalk'];
const wiredOutputs = ['output_usb', 'output_usb_host', 'output_rs422_1', 'output_rs422_2'];
const allOutputs = [...wiredOutputs, ...networkOutputs];
const outputSources = {
    wireless: 'Wireless sensors', usb_device: 'USB Device', usb_host: 'USB Host',
    rs422_1: 'RS422 1', rs422_2: 'RS422 2',
    nmea_pypilot: 'pypilot NMEA0183', nmea_signalk: 'signalk-server NMEA0183',
    nmea_tcp_client: 'TCP client NMEA0183', nmea_tcp_server: 'TCP server NMEA0183'
};
function sourcesForOutput(name) {
    const self = name === 'output_usb' ? 'usb_device' : name.slice(7);
    return Object.keys(outputSources).filter(source => source !== self &&
        (wiredOutputs.includes(name) || !source.startsWith('nmea_')));
}
function addOutputSources(values, outputs) {
    for (const name of outputs) {
        if (!gei(name) || !gei(name + '_sources')) continue;
        values[name + '_sources'] = sourcesForOutput(name).filter(source => gei(name + '_' + source).checked);
    }
}

function showOutputSources() {
    for (const name of allOutputs)
        if (gei(name) && gei(name + '_sources'))
            gei(name + '_sources').hidden = !gei(name).checked;
}
function showEnabledSettings(input) {
    const panel = gei(input.dataset.settings);
    if (!panel) return;
    panel.hidden = !input.checked;
    input.setAttribute('aria-expanded', String(input.checked));
}
// Init web socket when the page loads
window.addEventListener('load', onload);

function onload(event) {
    for (const input of document.querySelectorAll('input[data-settings]')) {
        input.addEventListener('change', () => showEnabledSettings(input));
        showEnabledSettings(input);
    }
    for (const name of allOutputs) {
        const group = gei(name + '_sources');
        if (!group) continue;
        const grid = document.createElement('div');
        grid.className = 'data-grid';
        for (const source of sourcesForOutput(name)) {
            const input = document.createElement('input');
            input.type = 'checkbox'; input.id = name + '_' + source;
            input.checked = source === 'wireless';
            const label = document.createElement('label');
            label.htmlFor = input.id; label.textContent = outputSources[source];
            grid.append(input, label);
        }
        group.append(grid);
    }
    for (const name of allOutputs)
        if (gei(name)) gei(name).addEventListener('change', showOutputSources);
    showOutputSources();
    initWebSocket();
}

var init_timeout = 1;
function initWebSocket() {
    console.log('Trying to open a WebSocket connection');
    var gateway = `${window.location.protocol === "https:" ? "wss" : "ws"}://${window.location.host}/ws`;
    websocket = new WebSocket(gateway);
    websocket.onopen = onOpen;
    websocket.onclose = onClose;
    websocket.onmessage = onMessage;
}

// When websocket is established, call the getReadings() function
function onOpen(event) {
    console.log('Connection opened');
    init_timeout = 1;
}

function onClose(event) {
    console.log('Connection closed');
    setTimeout(initWebSocket, init_timeout*1000);
    init_timeout++;
    if(init_timeout > 3)
        init_timeout = 3;
}

function handleOffsetChange(e) {
    let mac = e.getAttribute('data-mac');
    msg = {transmitters: {wind: {[mac]: {offset: Number(e.value)}}}};
    websocket.send(JSON.stringify(msg));
}

function handlePositionChange(e) {
    let mac = e.getAttribute('data-mac');
    msg = {transmitters: {wind: {[mac]: {position: e.value}}}};
    websocket.send(JSON.stringify(msg));
}

function circle(x, y, r) {
    ctx.ellipse(x, y, r, r, 0, 0, Math.PI*2);
}

function rad(x) {
    return x/180*Math.PI;
}

var lastWindReading;
window.addEventListener('mfd-theme-change', () => {
    if (ctx && lastWindReading) render(...lastWindReading);
});
function render(direction, knots)
{
    lastWindReading = [direction, knots];
    let w = canvas.width;
    let h = canvas.height;
    let u = w/20;
    let r = w/2-u;

    ctx.reset();
    const theme = getComputedStyle(document.documentElement);
    ctx.strokeStyle = theme.getPropertyValue('--muted').trim();
    ctx.fillStyle = theme.getPropertyValue('--fg').trim();
    ctx.lineWidth=5;
    circle(w/2, h/2, r);
    ctx.stroke();

    if(direction != null) {
        let x = Math.sin(rad(direction));
        let y = Math.cos(rad(direction));

        ctx.beginPath();
        ctx.moveTo(w/2-u*y, h/2-u*x);
        ctx.lineTo(w/2+x*r, h/2-y*r);
        ctx.lineTo(w/2+u*y, h/2+u*x);
        ctx.fill(); // Render the arrow
    }

    ctx.font = Math.round(w/4) + 'px serif';
    ctx.fillText(Math.round(knots) +' kt', w*.4, h*.7);    
}

var wind_sensors = {};
// Function that receives the message from the ESP32 with the readings
function toBool(v) {
    if (typeof v === "boolean") return v;
    if (typeof v === "number") return v !== 0;
    if (typeof v === "string") {
        const s = v.toLowerCase();
        return s === "1" || s === "true" || s === "yes" || s === "on";
    }
    return false;
}

function setElementValue(name, value) {
    let el = gei(name);
    if(!el)
        return;
    if(name==='color_scheme') {
        el.dataset.schemeValue=String(value);
        window.mfdTheme?.lcdOptions();
    }
    
    const tag = el.tagName.toLowerCase();

    if (tag === "input") {
        const type = (el.type || "").toLowerCase();

        if (type === "checkbox") {
            el.checked = toBool(value);
            if (el.dataset.settings) showEnabledSettings(el);
        } else
            el.value = value ?? "";
    } else if (tag === "textarea" || tag === "select")
        el.value = value ?? "";
    else
        el.textContent = value ?? "";
}

function onMessage(event) {
    var data = event.data;

    var msg = JSON.parse(data);
    if('wind' in msg && canvas)
        onWindMessage(msg['wind']);

    if('wifi_networks' in msg) {
        let table = gei('wifi_networks_table');
        let list = gei('ssids_list');
        if(table === null || list === null)
            return;
        networks = msg['wifi_networks']
        table.innerHTML = '<th>ssid</th><th>channel<th><th>rssi</th><th>encryption</th>';
        list.innerHTML = '';
        for (const n of networks) {
            const row = table.insertRow();
            row.innerHTML = `
        <td>${n.ssid}</td>
        <td>${n.channel}</td>
        <td>${n.rssi}</td>
        <td>${n.encryption}</td>
    `;
            list.innerHTML += `<option value="${n.ssid}">`
        }        
    }

    if('transmitters' in msg && gei('wind_sensors_table'))
        onTransmitters(msg['transmitters']);
    
    for (const [key, value] of Object.entries(msg))
        if (!allOutputs.some(name => key === name + '_sources'))
            setElementValue(key, value);
    if (typeof update_alarm_settings === 'function') update_alarm_settings(msg);
    if (typeof update_display_hardware === 'function') update_display_hardware(msg);

    for (const name of allOutputs) {
        if (!(name + '_sources' in msg)) continue;
        const selection = new Set(msg[name + '_sources']);
        for (const source of sourcesForOutput(name))
            if (gei(name + '_' + source))
                gei(name + '_' + source).checked = selection.has(source);
    }
    showOutputSources();

    if('signalk_addr' in msg) {
        // Settings send address and port separately; discovery info includes both.
        const server = msg.signalk_addr && 'signalk_port' in msg
            ? `${msg.signalk_addr}:${msg.signalk_port}` : msg.signalk_addr;
        setElementValue('signalk_addr', server);
        setElementValue('signalk_addr_native', server);
        const approval = gei('signalk_access_approval');
        if(approval) {
            if(server && server !== 'not detected')
                approval.href = `http://${server}/admin/#/security/access/requests`;
            else
                approval.removeAttribute('href');
        }
    }

    if('wifi_mode' in msg && gei('wifi_mode'))
        on_wifi_mode();
}

function onWindMessage(msg) {
    // message just updates active display
    if('direction' in msg) {
        let dirt = msg['direction'] === null ? '---' : msg['direction'].toFixed(1);
        gei('wind_direction').innerText = dirt;
    }
    if('knots' in msg)
        gei('wind_knots').innerText = msg['knots'].toFixed(2);

    if('accel' in msg)
        gei('wind_accel').innerText = `x=${msg.accel.x ?? '---'} y=${msg.accel.y ?? '---'} z=${msg.accel.z ?? '---'}`;
    
    if('direction' in msg && 'knots' in msg)
        render(msg['direction'], msg['knots']);
}

function onTransmittersWind(msg) {
    function inp(mac, v) {
        var options = '';
        for(o of ['Primary', 'Secondary', 'Port', 'Starboard', 'Ignored'])
            options += '<option value="' + o + '"' + (v == o ? ' selected' : '') + '>' + o + '</options>';
        return '<select data-mac="' + mac + '"style="width: 100%;" oninput="handlePositionChange(this)">' + options + '</select>';
    }

    function dir(mac, v) {
        return '<input type="number" data-mac="' + mac +
            '" min="0" max="360" step="2" value="0" onchange="handleOffsetChange(this)">';
    }

    var table = gei('wind_sensors_table');
    //mac Position Offset Direction Speed Latency
    for (var mac in msg) {
        let v = msg[mac];
        if(!(mac in wind_sensors)) {
            let row = table.insertRow(1);
            row.innerHTML = '<td></td>'.repeat(11);
            row.cells[0].innerText = mac;
            row.cells[1].innerHTML = inp(mac, v['position']);
            row.cells[2].innerHTML = dir(mac, v['offset']);
            if (!mac.startsWith('sx1262:'))
                row.cells[10].innerHTML = "<input class='button' type='button' style='width: 100%' value='ap' onclick='on_ap_sensor(\"" + mac + "\")'>";
            wind_sensors[mac] = row;
        }
        let row = wind_sensors[mac];

        if('position' in v)
            row.cells[1].querySelector('select').value = v['position']
        if('offset' in v)
            row.cells[2].querySelector('input').value = v['offset']
        if('direction' in v)
            row.cells[3].innerText = (v['direction'] === null) ? '---' : v['direction'].toFixed(1);
        if('knots' in v)
            row.cells[4].innerText = v['knots'] === null ? '---' : v['knots'].toFixed(2) + 'kt';
        if('dt' in v)
            row.cells[5].innerText = v['dt'] + 'ms';
        if('rate' in v)
            row.cells[6].innerText = v['rate'] + 'hz';
        if('packet_loss' in v)
            row.cells[7].innerText = v['packet_loss'] === null ? '---' : v['packet_loss'] + '%';
        if('runtime' in v)
            row.cells[8].innerText = v['runtime'] === null ? '---' : v['runtime'] + 's';
        row.cells[9].innerText = Number.isFinite(v.rssi) ? v.rssi.toFixed(1) : '---';
    }

    // remove any sensors we no longer receive
    for(mac in wind_sensors)
        if(!(mac in msg)) {
            table.deleteRow(wind_sensors[mac].rowIndex);
            delete wind_sensors[mac];
        }

    const detected = Object.keys(wind_sensors).length > 0;
    gei('wind_sensors_empty').hidden = detected;
    gei('wind_sensors_details').hidden = !detected;
}

function onTransmitters(msg) {
    onTransmittersWind(msg['wind'] || {});
}

function on_wifi_mode() {
    var mode = gei('wifi_mode').value;
    gei('wifi_ap').style.display = (mode == 'ap') ? 'grid' : 'none';
    gei('wifi_client').style.display = (mode == 'client') ? 'grid' : 'none';
}

function fields(ids) {
    return Object.fromEntries(
        ids.filter(id => gei(id)).map(id => {
            const el = gei(id);

            let value;
            if (el.type === "checkbox") {
                value = el.checked;   // true / false
            } else {
                value = el.value;
            }

            return [id, value];
        })
    );
}

function post(keys) {
    msg = fields(keys);
    websocket.send(JSON.stringify(msg));
}

function on_wifi_settings() {
    post(['wifi_mode', 'ap_ssid', 'ap_psk', 'client_ssid', 'client_psk', 'wifi_channel']);
}

function on_wired_data() {
    const values = fields(['input_usb', 'output_usb', 'usb_baud_rate',
          'input_usb_host', 'output_usb_host', 'usb_host_baud_rate',
          'input_rs422_1', 'output_rs422_1', 'rs422_1_baud_rate',
          'input_rs422_2', 'output_rs422_2', 'rs422_2_baud_rate']);
    addOutputSources(values, wiredOutputs);
    websocket.send(JSON.stringify(values));
}

function on_wifi_data() {
    const values = fields(['input_pypilot',
          'input_nmea_pypilot', 'output_nmea_pypilot',
          'input_nmea_signalk', 'output_nmea_signalk',
          'input_nmea_tcp_client', 'output_nmea_tcp_client', 'nmea_tcp_client_addr',
          'nmea_tcp_client_port',
          'input_nmea_tcp_server', 'output_nmea_tcp_server',
          'nmea_tcp_server_port',
          'input_signalk', 'output_signalk']);
    addOutputSources(values, networkOutputs);
    websocket.send(JSON.stringify(values));
}

function on_computation() {
    post(['compute_true_wind_from_gps', 'compute_true_wind_from_water',
          'compensate_wind_with_accelerometer']);
}

function cmd(cmd) {
    msg = {command : cmd};
    websocket.send(JSON.stringify(msg));
}

function on_ap_sensor(mac) {
    cmd("transmitters " + mac + " ap")
    alert('Look for the access point and connect directly to the sensor.');
}
