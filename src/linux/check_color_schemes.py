# Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.

"""Color scheme persistence, validation, failed writes and LCD selection."""
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile
import time
import urllib.request
import websocket
from PIL import Image

here = Path(__file__).resolve().parent
binary = os.environ.get('PYPILOT_MFD', str(here/'pypilot_mfd'))

with tempfile.TemporaryDirectory(prefix='mfd-color-schemes-') as directory:
    root = Path(directory)
    settings = root/'settings.json'
    settings.write_text(json.dumps(dict(magic='3A61CF00', input_pypilot=False,
        input_signalk=False, input_nmea_pypilot=False, input_nmea_signalk=False,
        input_nmea_tcp_client=False, input_nmea_tcp_server=False,
        show_status=False, enabled_dashboard_pages='D')))
    process = None
    generation = 0

    def start():
        global process, generation, url, screenshot
        generation += 1
        log = root/f'run-{generation}.log'
        screenshot = root/f'lcd-{generation}.ppm'
        with log.open('w') as output:
            process = subprocess.Popen([binary, '--rgb', '--headless', '--demo',
                '--no-sound', '--no-mdns', '--web-bind', '127.0.0.1', '--web-port', '0',
                '--dashboard-page', 'display_d', '--data-dir', str(root),
                '--screenshot', str(screenshot)], stdin=subprocess.PIPE,
                stdout=output, stderr=output, text=True)
        for _ in range(300):
            match = re.search(r'http://127\.0\.0\.1:(\d+)/', log.read_text())
            if match:
                url = 'http://127.0.0.1:'+match[1]
                return
            assert process.poll() is None, log.read_text()
            time.sleep(.02)
        raise AssertionError(log.read_text())

    def get():
        return json.load(urllib.request.urlopen(url+'/api/color_schemes', timeout=5))

    def send(action, id=None, **fields):
        ws = websocket.create_connection(url.replace('http:', 'ws:')+'/ws_dashboard',
                                         timeout=5, http_proxy_host=None)
        try:
            hello = json.loads(ws.recv()); assert hello.get('hello'), hello
            message=dict(op='color_schemes', action=action,
                         revision=fields.pop('revision', get()['revision']), **fields)
            if id is not None: message['id']=id
            ws.send(json.dumps(message))
            while True:
                reply = json.loads(ws.recv())
                if 'schemes' in reply or 'error' in reply: return reply
        finally:
            ws.close()

    def wait_setting(name):
        for _ in range(150):
            if json.loads(settings.read_text())['color_scheme'] == name: return
            time.sleep(.02)
        raise AssertionError(settings.read_text())

    def stop(expected_ring):
        # Allow the native display to render the accepted change before capture.
        time.sleep(.15)
        process.stdin.write('quit\n'); process.stdin.flush(); process.wait(timeout=5)
        assert process.returncode == 0
        assert Image.open(screenshot).getpixel((200,396)) == expected_ring

    try:
        start(); initial = get()
        assert len(initial['schemes']) == 5
        assert all(len(s['colors']) == 10 for s in initial['schemes'].values())
        colors = dict(initial['schemes']['dark']['colors'], gauge_ring=48)
        saved = send('save', 'harbor', label='Harbor', colors=colors)
        assert saved['schemes']['harbor']['colors'] == colors and not saved['schemes']['harbor']['builtin']
        process.stdin.write('set color_scheme harbor\n'); process.stdin.flush()
        wait_setting('harbor')
        disk = json.loads((root/'color-schemes.json').read_text())
        assert list(disk['schemes']) == ['harbor'] and len(disk['schemes']['harbor']['colors']) == 10
        stop((255,0,0)); start()
        assert get()['revision'] == saved['revision']
        assert get()['schemes']['harbor']['colors'] == colors
        wait_setting('harbor')
        print('PASS ten RGB222 slots, named save, atomic JSON, stable revision and LCD selection after restart', flush=True)

        # Restoring a built-in must retain custom schemes and their selection.
        changed = send('save', 'dark', label='Ignored for built-in', colors=colors)
        assert changed['schemes']['dark']['modified']
        restored = send('restore', 'dark')
        assert not restored['schemes']['dark']['modified'] and 'harbor' in restored['schemes']
        assert restored['schemes']['dark']['colors'] == initial['schemes']['dark']['colors']
        before = (root/'color-schemes.json').read_bytes()
        revision = get()['revision']
        for bad in [dict(colors, gauge_ring=64), dict(colors, gauge_ring=-1),
                    dict(colors, gauge_ring=1.5), dict(colors, extra=1),
                    {k:v for k,v in colors.items() if k!='text'}]:
            assert 'error' in send('save', 'harbor', label='Harbor', colors=bad)
        assert 'error' in send('save', '../outside', label='Bad', colors=colors)
        assert 'error' in send('save', 'harbor', label='Harbor', colors=colors, revision=revision^1)
        assert 'error' in send('delete', 'dark')
        assert get()['revision'] == revision and (root/'color-schemes.json').read_bytes() == before

        # Force fopen of the staging file to fail. Memory and the old file must
        # remain unchanged; a successful JSON reply must never precede a write.
        blocker = root/f'color-schemes.json.tmp.{process.pid}'
        blocker.mkdir()
        try:
            assert 'error' in send('save', 'harbor', label='Harbor', colors=dict(colors,gauge_ring=60))
        finally:
            blocker.rmdir()
        assert get()['revision'] == revision and (root/'color-schemes.json').read_bytes() == before
        print('PASS restore preserves custom schemes; invalid/stale updates and failed writes preserve the old palette', flush=True)

        stop((255,0,0)); start()
        assert 'harbor' in get()['schemes']
        assert 'harbor' not in send('delete', 'harbor')['schemes']
        wait_setting('dark'); stop((0,255,0))

        start()
        for id in ('harbor','ocean'):
            assert id in send('save', id, label=id.capitalize(), colors=colors)['schemes']
        for id in ('dark','day'):
            assert send('save', id, label=id, colors=colors)['schemes'][id]['modified']
        process.stdin.write('set color_scheme harbor\n'); process.stdin.flush()
        wait_setting('harbor')
        before = (root/'color-schemes.json').read_bytes()
        snapshot = get()
        assert 'error' in send('restore_all', revision=snapshot['revision']^1)
        blocker = root/f'color-schemes.json.tmp.{process.pid}'
        blocker.mkdir()
        try:
            assert 'error' in send('restore_all')
        finally:
            blocker.rmdir()
        assert get() == snapshot and (root/'color-schemes.json').read_bytes() == before
        wait_setting('harbor')
        reset = send('restore_all')
        assert reset['schemes'] == initial['schemes']
        assert json.loads((root/'color-schemes.json').read_text())['schemes'] == {}
        wait_setting('dark'); stop((0,255,0)); start()
        assert get()['schemes'] == initial['schemes']
        wait_setting('dark'); stop((0,255,0))
        print('PASS Restore all removes every custom/override atomically; stale/failed resets preserve data; reset and Dark fallback survive restart', flush=True)

        # A truncated/corrupt file falls back to built-ins at startup.
        (root/'color-schemes.json').write_text('{incomplete')
        start(); assert len(get()['schemes']) == 5; stop((0,255,0))
        print('PASS active custom deletion returns LCD to Dark; corrupt palette file uses built-in defaults', flush=True)
    finally:
        if process and process.poll() is None:
            process.terminate(); process.wait(timeout=5)
