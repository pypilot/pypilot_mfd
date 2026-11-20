# Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.

"""Native dashboard integration: real renderer, rotation, live saves and selection."""
import copy
import http.client
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile
import time
import websocket

binary = os.environ.get('PYPILOT_MFD', str(Path(__file__).resolve().parent/'pypilot_mfd'))
widgets = {
    'wind': dict(type='wind', item='wind_angle', fill=True),
    'speed': dict(type='numeric', item='gps_speed', fill=False),
    'heel': dict(type='heel', item='heel', fill=True),
    'gauge': dict(type='gauge', item='rudder', fill=True),
    'horizontal': dict(type='history', item='pressure', range='1d', orientation='horizontal', fill=True),
    'vertical': dict(type='history', item='wind_angle', range='5m', orientation='vertical', fill=True),
}
landscape = dict(rows=2, cols=3, cells=[
    'wind', dict(rows=2, cols=1, cells=['speed', 'heel']), 'horizontal',
    'vertical', 'gauge', None])
portrait = dict(rows=3, cols=2, cells=[
    'wind', 'vertical', dict(rows=2, cols=1, cells=['speed', 'heel']), 'gauge',
    'horizontal', None])
square = dict(rows=2, cols=3, cells=['speed','heel','gauge','wind','horizontal','vertical'])
probe = dict(id='probe', name='Probe <one>', widgets=widgets,
             layouts=dict(portrait=portrait, square=square, landscape=landscape))
second = dict(id='second', name='Second', widgets={'w0':dict(type='numeric',item='depth')},
              layouts=dict(future=dict(note='reserved'), square=dict(rows=2,cols=1,
                  cells=[dict(widget='w0',height=1/3,fill=True),None])))
config = dict(version=2, pages=[probe, second])

def check_grid(grid, bounds):
    x,y,w,h = bounds
    gx,gy,gw,gh = grid['rect']
    assert x <= gx <= gx+gw <= x+w and y <= gy <= gy+gh <= y+h, (grid,bounds)
    x,y,w,h = grid['rect']
    for child in grid['cells']:
        if child is None: continue
        cx,cy,cw,ch = child['rect']
        assert x <= cx <= cx+cw <= x+w and y <= cy <= cy+ch <= y+h, (child,bounds)
        if 'cells' in child: check_grid(child,child['rect'])

def receive(w, predicate):
    deadline=time.monotonic()+6
    while time.monotonic()<deadline:
        m=json.loads(w.recv())
        if predicate(m): return m
    raise AssertionError('Missing WebSocket response')

def sentence(body):
    checksum=0
    for c in body: checksum^=ord(c)
    return f'${body}*{checksum:02X}\n'

with tempfile.TemporaryDirectory(prefix='mfd-dashboard-lcd.') as directory:
    root=Path(directory)
    (root/'dashboard.json').write_text(json.dumps(config))
    (root/'settings.json').write_text(json.dumps(dict(magic='3A61CF00',input_pypilot=False,
        input_signalk=False, input_usb=True, output_signalk=False, disabled_dashboard_pages='', enabled_pages='ABCD')))
    for display, dimensions in [('rgb',(800,480)),('mono',(256,160))]:
        for rotation in range(4):
            image=root/'frame.ppm'; dump=root/'geometry.json'
            result=subprocess.run([binary,'--no-sound','--no-network','--no-web',
                '--headless','--'+display,'--rotation',str(rotation),'--data-dir',str(root),'--demo',
                '--dashboard-page','probe','--run-for','.7','--screenshot',str(image),
                '--dump-dashboard',str(dump),'--trace-data'],
                input=sentence('IIXDR,A,8,D,ROLL')+sentence('IIRSA,-7,A,,V'),
                capture_output=True,text=True,timeout=15)
            assert result.returncode==0,result.stderr
            assert re.search(r'DATA \d+ 18 USB 8\b', result.stderr),result.stderr
            assert re.search(r'DATA \d+ 20 USB -7\b', result.stderr),result.stderr
            assert 'off screen' not in result.stdout+result.stderr, (display,rotation,result.stdout)
            assert 'gradient out of range' not in result.stdout+result.stderr, (display,rotation,result.stdout)
            geometry=json.loads(dump.read_text())
            assert geometry['selected']==0
            assert geometry['pages'][0]['aspect']==('portrait' if rotation%2 else 'landscape')
            assert geometry['pages'][1]['aspect']=='square'  # missing-aspect fallback
            bounds=[0,0,geometry['width'],geometry['height']]
            for p in geometry['pages']: check_grid(p['grid'],bounds)
            with image.open('rb') as f:
                assert f.readline()==b'P6\n'
                assert tuple(map(int,f.readline().split()))==dimensions
                assert f.readline()==b'255\n'
                pixels=f.read()
            colors=set(zip(pixels[::3],pixels[1::3],pixels[2::3]))
            assert len(colors)>1
            if display=='mono': assert colors <= {(i,i,i) for i in (0,85,170,255)}
    print('PASS native RGB/mono widgets, four rotations, nested bounds and aspect fallback',flush=True)

    # Real web save while the LCD is rendering; preserve the active stable ID,
    # refresh immediately, and safely handle disabling/deleting that page.
    output=(root/'run.log').open('w')
    proc=subprocess.Popen([binary,'--rgb','--headless','--no-sound','--no-mdns','--demo',
        '--web-bind','127.0.0.1','--web-port','0','--data-dir',str(root),
        '--dashboard-page','probe'],stdin=subprocess.PIPE,stdout=output,stderr=output,text=True)
    output.close()
    sockets=[]
    try:
        for _ in range(300):
            log=(root/'run.log').read_text()
            match=re.search(r'Web server listening on http://127\.0\.0\.1:(\d+)/',log)
            if match: break
            assert proc.poll() is None,log
            time.sleep(.02)
        assert match,log
        port=int(match[1])
        def get(path):
            c=http.client.HTTPConnection('127.0.0.1',port,timeout=5);c.request('GET',path)
            response=c.getresponse();assert response.status==200
            body=response.read().decode();c.close();return body
        def ws(path):
            w=websocket.create_connection(f'ws://127.0.0.1:{port}/{path}',timeout=6,http_proxy_host=None)
            sockets.append(w);return w
        dashboard=ws('ws_dashboard');receive(dashboard,lambda m:m.get('hello'))
        controls=ws('ws');receive(controls,lambda m:'cur_page' in m)
        def settings():
            controls.send('{}')
            return receive(controls,lambda m:'cur_page' in m)
        def wait_page(index):
            for _ in range(60):
                if settings()['cur_page']==index: return
                time.sleep(.05)
            raise AssertionError('LCD selection did not update')
        html=get('/display_pages')
        assert settings()['enabled_dashboard_pages']=='AA,AB'
        proc.stdin.write('get enabled_dashboard_pages\n');proc.stdin.flush()
        for _ in range(100):
            if 'AA,AB' in (root/'run.log').read_text().splitlines(): break
            time.sleep(.02)
        else: raise AssertionError('Console omitted dashboard page letters')
        assert "id='page1'" in html and "id='page2'" in html
        assert 'Probe &lt;one&gt;' in html and "data-dashboard='probe'" in html
        def save(updated):
            state=json.loads(get('/api/dashboard'))
            dashboard.send(json.dumps(dict(op='save',revision=state['revision'],epoch=state['epoch'],config=updated)))
            receive(dashboard,lambda m:m.get('saved'))
        reordered=copy.deepcopy(config);reordered['pages'].reverse()
        reordered['pages'][1]['name']='Renamed live'
        save(reordered);wait_page(1)
        assert 'Renamed live' in get('/display_pages')
        # Page 2 is now probe: console and web both edit the public selection.
        proc.stdin.write('set enabled_dashboard_pages AA\n');proc.stdin.flush()
        wait_page(0)
        assert settings()['enabled_dashboard_pages']=='AA'
        assert set(json.loads(get('/api/dashboard'))['page_selection']['disabled'])=={'probe'}
        assert "name='2' id='page2' checked" not in get('/display_pages')
        save(config)
        for _ in range(100):
            if settings()['enabled_dashboard_pages']=='AB': break
            time.sleep(.02)
        else: raise AssertionError('Disabled dashboard choice changed after reordering')
        save(reordered)
        controls.send(json.dumps(dict(enabled_dashboard_pages='AA,AB')))
        receive(controls,lambda m:m.get('enabled_dashboard_pages')=='AA,AB')
        time.sleep(.1)
        proc.stdin.write('dashboard probe\n');proc.stdin.flush();wait_page(1)
        save(dict(version=2,pages=[second]));wait_page(0)
        assert 'Renamed live' not in get('/display_pages')
        assert json.loads((root/'dashboard.json').read_text())['pages']==[second]
        assert settings()['enabled_dashboard_pages']=='AA'
        print('PASS A-Y preserved, escaped labels, live rename/reorder, stable selection, disable/delete and console selection',flush=True)
    finally:
        for w in sockets: w.close()
        proc.terminate();proc.wait(timeout=5)
