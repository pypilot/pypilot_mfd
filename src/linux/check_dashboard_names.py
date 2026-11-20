# Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.

"""Migrate old labels without replacing layouts; stable console page letters."""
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
defaults=json.loads((here/'../data/dashboard-presets.json').read_text())
assert len(defaults['pages'])==26 and defaults['pages'][-1]['name']=='Sailing'

def receive(ws,predicate):
    deadline=time.monotonic()+6
    while time.monotonic()<deadline:
        message=json.loads(ws.recv())
        if predicate(message): return message
    raise AssertionError('No expected reply')

with tempfile.TemporaryDirectory(prefix='mfd-page-names-') as directory:
    root=Path(directory)
    old=copy.deepcopy(defaults)
    for i,page in enumerate(old['pages'][:25]):
        page['name']=('Dashboard' if i%2 else 'Display ')+chr(65+i)
    old['pages'][0]['id']='legacy_wind'
    next(w for w in old['pages'][0]['widgets'].values() if w['item']=='wind_angle')['label']='My edited wind'
    old['pages'][1]['name']='My wind page' # A deliberate rename is retained.
    sailing=old['pages'].pop();sailing['id']='sailing';sailing['builtin']=''
    custom=copy.deepcopy(sailing);custom.update(id='A',name='Custom instruments',builtin='')
    old['pages'][:0]=[sailing,custom]
    (root/'dashboard.json').write_text(json.dumps(old))
    (root/'settings.json').write_text(json.dumps(dict(magic='3A61CF00',dashboard_navigation_v2=True,
        input_pypilot=False,input_signalk=False,output_signalk=False,input_nmea_pypilot=False,
        input_nmea_signalk=False,input_nmea_tcp_client=False,input_nmea_tcp_server=False,
        disabled_dashboard_pages='legacy_wind sailing',cur_page=3)))
    with (root/'run.log').open('w') as log:
        proc=subprocess.Popen([binary,'--no-sound','--no-mdns','--web-bind','127.0.0.1',
            '--web-port','0','--data-dir',str(root)],stdin=subprocess.PIPE,stdout=log,stderr=log,text=True)
    sockets=[]
    try:
        for _ in range(200):
            match=re.search(r'http://127\.0\.0\.1:(\d+)/',(root/'run.log').read_text())
            if match: break
            assert proc.poll() is None,(root/'run.log').read_text()
            time.sleep(.025)
        assert match
        url='http://127.0.0.1:'+match[1]
        def get():
            with urllib.request.urlopen(url+'/api/dashboard',timeout=5) as r: return json.load(r)
        def connect(path):
            ws=websocket.create_connection(url.replace('http:','ws:')+'/'+path,timeout=5,http_proxy_host=None)
            sockets.append(ws);return ws
        control=connect('ws');receive(control,lambda m:'cur_page' in m)
        dashboard=connect('ws_dashboard');receive(dashboard,lambda m:m.get('hello'))
        state=get();config=state['config']
        assert state['builtin_pages']['legacy_wind']=='display_a'
        assert state['builtin_pages']['sailing']=='display_z'
        assert 'A' not in state['builtin_pages']
        assert [p['id'] for p in config['pages']]==[p['id'] for p in old['pages']]
        for i,(before,after) in enumerate(zip(old['pages'],config['pages'])):
            assert before['widgets']==after['widgets'] and before['layouts']==after['layouts']
            if i>=2: assert after['name']==('My wind page' if i==3 else defaults['pages'][i-2]['name'])
        assert json.loads((root/'dashboard.json').read_text())==old
        assert set(state['page_selection']['disabled'])=={'legacy_wind','sailing'}
        def command(line): proc.stdin.write(line+'\n');proc.stdin.flush()
        def wait_page(index):
            for _ in range(120):
                control.send('{}');s=receive(control,lambda m:'cur_page' in m)
                if s['cur_page']==index:return s
                time.sleep(.025)
            raise AssertionError((index,s['cur_page']))
        command('dashboard')
        for _ in range(100):
            log=(root/'run.log').read_text()
            if 'AA Custom instruments\n' in log:break
            time.sleep(.025)
        assert 'A Wind gauges with stats (disabled)\n' in log
        assert 'B My wind page\n' in log and 'Z Sailing (disabled)\n' in log
        assert not re.search(r'^\d+ .*: ',log,re.M)
        command('dashboard A');s=wait_page(2);assert 'A' in s['enabled_dashboard_pages'].split(',')
        command('dashboard A disable');s=wait_page(3);assert 'A' not in s['enabled_dashboard_pages'].split(',')
        command('dashboard A disable');assert wait_page(3)['enabled_dashboard_pages']==s['enabled_dashboard_pages']
        command('dashboard z');s=wait_page(0);assert 'Z' in s['enabled_dashboard_pages'].split(',')
        command('dashboard Z disable');s=wait_page(1);assert 'Z' not in s['enabled_dashboard_pages'].split(',')
        command('dashboard A');wait_page(2)
        saved=copy.deepcopy(config);saved['pages'].reverse()
        dashboard.send(json.dumps(dict(op='save',epoch=state['epoch'],revision=state['revision'],config=saved)))
        receive(dashboard,lambda m:m.get('saved'))
        wait_page(24)
        command('dashboard Z');wait_page(26)
        command('dashboard A');wait_page(24)
        command('dashboard AA');wait_page(25)
        command('dashboard sailing');wait_page(26) # Existing ID-based scripts keep working.
        assert json.loads((root/'dashboard.json').read_text())==saved
        command('help')
        command('dashboard_layout')
        command('get cur_page')
        for _ in range(100):
            log=(root/'run.log').read_text()
            if re.search(r'^26$',log,re.M):break
            time.sleep(.025)
        assert 'command not found' in log and 'print LCD dashboard cell rectangles' not in log
        assert re.search(r'^26$',log,re.M),log
        print('PASS old names migrate with widgets/IDs/disabled state intact; Z Sailing and custom AA')
        print('PASS dashboard letters list/select/enable/disable, repeat safely, follow reordering and retain ID aliases')
        print('PASS geometry dump removed from interactive commands; subsequent console commands work')
    finally:
        for ws in sockets: ws.close()
        proc.terminate()
        try: proc.wait(timeout=5)
        except subprocess.TimeoutExpired: proc.kill();proc.wait()
