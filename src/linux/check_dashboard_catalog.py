# Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.

"""Full dashboard catalog: large saves, numeric selection and persisted layouts."""
import copy
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile
import time
import urllib.request
import websocket

here=Path(__file__).resolve().parent
binary=os.environ.get('PYPILOT_MFD',str(here/'pypilot_mfd'))
config=json.loads((here/'../data/dashboard-presets.json').read_text())
assert len(config['pages'])==26

def receive(ws,field):
    deadline=time.monotonic()+6
    while time.monotonic()<deadline:
        data=json.loads(ws.recv())
        if field in data:return data
    raise AssertionError('Missing '+field)

with tempfile.TemporaryDirectory(prefix='mfd-catalog-') as directory:
    root=Path(directory)
    (root/'dashboard.json').write_text(json.dumps(config,indent=2))
    (root/'settings.json').write_text(json.dumps(dict(magic='3A61CF00',input_pypilot=False,pypilot_addr='',
        input_signalk=False,output_signalk=False,enabled_pages='ABCDEFGHIJKLMNOPQRSTUVWXY',disabled_dashboard_pages='')))
    def start():
        with (root/'run.log').open('w') as log:
            process=subprocess.Popen([binary,'--no-sound','--no-mdns','--web-bind','127.0.0.1',
                '--web-port','0','--data-dir',str(root)],stdin=subprocess.PIPE,stdout=log,stderr=log,text=True)
        for _ in range(500):
            match=re.search(r'http://127.0.0.1:(\d+)/',(root/'run.log').read_text())
            if match:return process,'http://127.0.0.1:'+match[1]
            assert process.poll() is None,(root/'run.log').read_text()
            time.sleep(.02)
        process.terminate();process.wait();raise AssertionError('No catalog server')
    process,url=start();sockets=[]
    def get(path):
        with urllib.request.urlopen(url+path,timeout=5) as r:return r.read().decode()
    def connect(path):
        ws=websocket.create_connection(url.replace('http:','ws:')+'/'+path,timeout=6,http_proxy_host=None)
        sockets.append(ws);return ws
    try:
        state=json.loads(get('/api/dashboard'));assert state['config']==config
        assert state['limits']['pages']==32 and state['limits']['bytes']>=65536
        controls=connect('ws');receive(controls,'cur_page')
        controls.send(json.dumps(dict(enabled_dashboard_pages='A,L,Y')))
        receive(controls,'enabled_dashboard_pages')
        deadline=time.monotonic()+5
        while True:
            html=get('/display_pages')
            if "name='12' id='page12' checked" in html:break
            assert time.monotonic()<deadline;time.sleep(.05)
        assert "name='2' id='page2' checked" not in html
        assert "name='25' id='page25' checked" in html
        process.stdin.write('dashboard Y\n');process.stdin.flush()
        for _ in range(100):
            controls.send('{}');settings=receive(controls,'cur_page')
            if settings['cur_page']==24:break
            time.sleep(.03)
        assert settings['cur_page']==24 and settings['enabled_dashboard_pages']=='A,L,Y'
        print('PASS 26-page load and letter selection A, L and Y without aliasing',flush=True)
        dashboard=connect('ws_dashboard');receive(dashboard,'hello')
        expanded=copy.deepcopy(config)
        largest=max(config['pages'],key=lambda p:len(json.dumps(p)))
        for i in range(6):
            page=copy.deepcopy(largest);page['id']=f'extra_{i}';page['name']=f'Extra {i}'
            expanded['pages'].append(page)
        message=json.dumps(dict(op='save',epoch=state['epoch'],revision=state['revision'],config=expanded))
        assert 32768<len(message.encode())<state['limits']['bytes']
        dashboard.send(message);receive(dashboard,'saved')
        assert json.loads(get('/api/dashboard'))['config']==expanded
        assert json.loads((root/'dashboard.json').read_text())==expanded
        too_many=copy.deepcopy(expanded);extra=copy.deepcopy(too_many['pages'][0]);extra['id']='extra_8';too_many['pages'].append(extra)
        state=json.loads(get('/api/dashboard'))
        dashboard.send(json.dumps(dict(op='save',epoch=state['epoch'],revision=state['revision'],config=too_many)))
        assert '32' in receive(dashboard,'error')['error']
        assert json.loads(get('/api/dashboard'))['config']==expanded
        for ws in sockets:ws.close()
        sockets=[];process.terminate();process.wait(timeout=5)
        process,url=start()
        assert json.loads(get('/api/dashboard'))['config']==expanded
        print('PASS >32 KiB WebSocket save, 32-page bound and large-layout restart persistence',flush=True)
    finally:
        for ws in sockets:ws.close()
        process.terminate();process.wait(timeout=5)
