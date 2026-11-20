# Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.

"""Embedded defaults, shared page selection, LCD navigation and persistence."""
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

def receive(ws,predicate):
    deadline=time.monotonic()+6
    while time.monotonic()<deadline:
        message=json.loads(ws.recv())
        if predicate(message):return message
    raise AssertionError('Expected WebSocket response did not arrive')

with tempfile.TemporaryDirectory(prefix='mfd-page-controls-') as directory:
    root=Path(directory)
    (root/'settings.json').write_text(json.dumps(dict(magic='3A61CF00',input_usb=True,
        input_pypilot=False,input_signalk=False,output_signalk=False,input_nmea_pypilot=False,
        input_nmea_signalk=False,input_nmea_tcp_client=False,input_nmea_tcp_server=False,cur_page=27)))
    def start():
        log=(root/'run.log').open('w')
        process=subprocess.Popen([binary,'--rgb','--headless','--no-sound','--no-mdns',
            '--web-bind','127.0.0.1','--web-port','0','--data-dir',str(root)],
            stdin=subprocess.PIPE,stdout=log,stderr=log,text=True)
        log.close()
        for _ in range(200):
            match=re.search(r'http://127\.0\.0\.1:(\d+)/',(root/'run.log').read_text())
            if match:return process,'http://127.0.0.1:'+match[1]
            assert process.poll() is None,(root/'run.log').read_text()
            time.sleep(.025)
        process.kill();process.wait();raise AssertionError('No HTTP listener')
    proc,url=start();sockets=[]
    def get():
        with urllib.request.urlopen(url+'/api/dashboard',timeout=5) as response:return json.load(response)
    def connect(path):
        ws=websocket.create_connection(url.replace('http:','ws:')+path,timeout=5,http_proxy_host=None)
        sockets.append(ws);return ws
    def action(ws,op,**fields):
        ws.send(json.dumps(dict(op=op,epoch=get()['epoch'],**fields)))
        return receive(ws,lambda m:m.get('selection_saved') or 'error' in m)
    def wait_page(index):
        for _ in range(80):
            control.send('{}')
            settings=receive(control,lambda m:'cur_page' in m)
            if settings['cur_page']==index:return settings
            time.sleep(.025)
        raise AssertionError(('LCD did not change page',index,settings['cur_page']))
    def save(ws,config):
        state=get()
        ws.send(json.dumps(dict(op='save',epoch=state['epoch'],revision=state['revision'],config=config)))
        response=receive(ws,lambda m:m.get('saved') or 'error' in m)
        assert response.get('saved'),response
    try:
        initial=get()
        assert initial['config']==defaults and len(initial['builtin_pages'])==26
        assert not (root/'dashboard.json').exists()
        a=connect('/ws_dashboard');receive(a,lambda m:m.get('hello'))
        b=connect('/ws_dashboard');receive(b,lambda m:m.get('hello'))
        control=connect('/ws');receive(control,lambda m:'cur_page' in m)
        assert 'dashboard_navigation_v2' not in wait_page(2)  # Old index 27 migrates to 2; marker is no longer saved.
        control.send(json.dumps(dict(cur_page=0)))
        wait_page(0)
        result=action(a,'set_enabled',id='display_a',enabled=False)
        assert result.get('selection_saved') and 'display_a' in result['page_selection']['disabled']
        receive(b,lambda m:'display_a' in m.get('page_selection',{}).get('disabled',[]))
        wait_page(1)
        assert 'A' not in json.loads((root/'settings.json').read_text())['enabled_dashboard_pages'].split(',')
        assert 'error' in action(a,'set_enabled',id='missing',enabled=True)
        assert 'error' in action(a,'set_enabled',id='display_a',enabled=1)
        control.send(json.dumps(dict(enabled_dashboard_pages='')))
        receive(control,lambda m:m.get('enabled_dashboard_pages')=='')
        wait_page(-1)
        result=action(a,'set_enabled',id='display_c',enabled=True)
        disabled=set(result['page_selection']['disabled'])
        assert len(disabled)==25 and 'display_c' not in disabled
        wait_page(2)
        reordered=copy.deepcopy(defaults);reordered['pages'].reverse()
        save(a,reordered)
        for _ in range(100):
            stored=json.loads((root/'settings.json').read_text())
            if stored['cur_page']==23 and stored['enabled_dashboard_pages']=='C':break
            time.sleep(.025)
        else:raise AssertionError('Reordered LCD selection was not persisted')
        assert wait_page(23)['enabled_dashboard_pages']=='C'
        assert set(get()['page_selection']['disabled'])==disabled
        save(a,defaults);wait_page(2)
        print('PASS embedded A-Z defaults, shared enabled checkbox, LCD skipping, all-disabled and stable IDs',flush=True)

        result=action(a,'auto_enable')
        assert len(result['page_selection']['disabled'])==26
        wait_page(-1)
        body='IIMWV,40,R,12.5,N,A';checksum=0
        for char in body:checksum^=ord(char)
        a.send(json.dumps(dict(op='subscribe',values=['wind_speed'],histories=[])))
        receive(a,lambda m:m.get('subscribed'))
        proc.stdin.write(f'${body}*{checksum:02X}\n');proc.stdin.flush()
        receive(a,lambda m:m.get('values',{}).get('wind_speed',{}).get('value')==12.5)
        result=action(a,'auto_enable')
        enabled={p['id'] for p in defaults['pages']}-set(result['page_selection']['disabled'])
        assert enabled=={'display_a','display_b','display_c'},enabled
        assert wait_page(0)['enabled_dashboard_pages']=='A,B,C'
        for ws in sockets:ws.close()
        sockets=[];proc.terminate();proc.wait(timeout=5)
        proc,url=start()
        control=connect('/ws');receive(control,lambda m:'cur_page' in m)
        assert wait_page(0)['enabled_dashboard_pages']=='A,B,C'
        assert set(get()['page_selection']['disabled'])==set(result['page_selection']['disabled'])
        print('PASS auto-enable follows available data and survives restart',flush=True)
    finally:
        for ws in sockets:ws.close()
        if proc.poll() is None:proc.terminate()
        proc.wait(timeout=5)

    for mode in ['rgb','mono']:
        state=root/mode;state.mkdir()
        (state/'dashboard.json').write_text(json.dumps(defaults))
        (state/'settings.json').write_text(json.dumps(dict(magic='3A61CF00',enabled_pages='',
            disabled_dashboard_pages='',show_status=False)))
        run=subprocess.run([str(here/'../tests/testdisplaypages'),mode,str(state),'0','0'],
            input='',capture_output=True,text=True,timeout=15,
            env={**os.environ,'MFD_CHECK_PAGE_NAVIGATION':'1'})
        assert run.returncode==0,run.stdout+run.stderr
        print('\n'.join(line for line in run.stdout.splitlines() if line.startswith('PASS')),flush=True)
