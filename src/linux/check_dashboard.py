# Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.

"""Dashboard integration: real HTTP/WS, history, validation, storage and reconnects."""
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

def receive(ws, predicate, timeout=6):
    deadline=time.monotonic()+timeout
    while time.monotonic()<deadline:
        message=json.loads(ws.recv())
        if predicate(message): return message
    raise AssertionError('Missing expected WebSocket message')

with tempfile.TemporaryDirectory(prefix='mfd-dashboard-check.') as directory:
    root=Path(directory)
    settings=dict(magic='3A61CF00', input_pypilot=False, pypilot_addr='', input_usb=True,
                  input_signalk=False, output_signalk=False)
    (root/'settings.json').write_text(json.dumps(settings))
    def start():
        output=(root/'run.log').open('w')
        proc=subprocess.Popen([binary,'--no-sound','--no-mdns','--demo',
            '--web-bind','127.0.0.1','--web-port','0','--data-dir',str(root)],
            stdin=subprocess.DEVNULL,stdout=output,stderr=output)
        output.close()
        for _ in range(300):
            match=re.search(r'Web server listening on http://127\.0\.0\.1:(\d+)/',(root/'run.log').read_text())
            if match:return proc,int(match[1])
            assert proc.poll() is None,(root/'run.log').read_text()
            time.sleep(.02)
        proc.kill();proc.wait();raise AssertionError('Server did not start')
    proc,port=start();sockets=[]
    def get(path):
        c=http.client.HTTPConnection('127.0.0.1',port,timeout=5);c.request('GET',path)
        r=c.getresponse();result=r.status,json.loads(r.read());c.close();return result
    def connect():
        w=websocket.create_connection(f'ws://127.0.0.1:{port}/ws_dashboard',timeout=5,http_proxy_host=None)
        sockets.append(w);hello=json.loads(w.recv());assert hello.get('hello'),hello;return w
    def send(w,message,key):
        w.send(json.dumps(message));return receive(w,lambda m:key in m)
    try:
        status,initial=get('/api/dashboard');assert status==200
        config=initial['config'];assert len(config['pages'])==26
        assert get('/api/history?item=latitude&range=5m')[0]==400
        assert get('/api/history?item=wind_speed&range=bad')[0]==400
        assert not (root/'dashboard.json').exists()
        w=connect()
        send(w,dict(op='subscribe',values=['wind_angle','wind_speed','pressure'],histories=['wind_speed/5m']), 'subscribed')
        status,snapshot=get('/api/history?item=wind_speed&range=5m')
        assert status==200 and snapshot['duration']==300 and snapshot['data']
        state=copy.deepcopy(snapshot);changes=appended=stats_only=0;deadline=time.monotonic()+7
        while time.monotonic()<deadline:
            message=json.loads(w.recv())
            for update in message.get('histories',[]):
                if update.get('revision',0)<=state['revision'] and not update.get('reset'):continue
                assert not update.get('reset'),update
                assert update['base']==state['revision'],(update,state)
                if update.get('drop'):state['data']=state['data'][update['drop']:]
                state['data'].extend(update.get('append',[]));appended+=len(update.get('append',[]))
                stats_only+=int(not update.get('append') and ('high' in update or 'low' in update))
                for field in ('revision','now','high','low'):
                    if field in update:state[field]=update[field]
                changes+=1
        assert changes and appended and stats_only,(changes,appended,stats_only)
        fresh=get('/api/history?item=wind_speed&range=5m')[1]
        # Every incrementally assembled sample still within the window agrees
        # with an independently fetched snapshot (which may be slightly newer).
        latest={tuple(p[:1]+p[2:]):p[1] for p in fresh['data']}
        for point in state['data']:
            if point[0]>=fresh['now']-fresh['duration']:assert latest[tuple(point[:1]+point[2:])]==point[1]
        assert fresh['high']>=fresh['low']
        print('PASS initial GET, incremental plot samples, independent extrema and live readings',flush=True)
        other=connect()
        edited=copy.deepcopy(config);edited['pages'][0]['name']='Saved sailing'
        revision=initial['revision']
        invalid=copy.deepcopy(edited);invalid['pages'][0]['layouts']['portrait']['cells'][0]='missing_widget'
        assert 'error' in send(w,dict(op='save',epoch=initial['epoch'],revision=revision,config=invalid),'error')
        assert not (root/'dashboard.json').exists()
        for change in ({'fill':'yes'}, {'width':-1}, {'height':1.1}, {'width':'third'}):
            invalid=copy.deepcopy(edited)
            invalid['pages'][0]['layouts']['portrait'].update(change)
            assert 'error' in send(w,dict(op='save',epoch=initial['epoch'],revision=revision,config=invalid),'error')
        for cell in ({'widget':'missing','width':.5}, {'widget':9},
                     {'widget':'wind','height':0}, {'widget':'wind','cells':[]}):
            invalid=copy.deepcopy(edited)
            invalid['pages'][0]['layouts']['portrait']['cells'][0]=cell
            assert 'error' in send(w,dict(op='save',epoch=initial['epoch'],revision=revision,config=invalid),'error')
        saved=send(w,dict(op='save',epoch=initial['epoch'],revision=revision,config=edited),'saved')
        assert json.loads((root/'dashboard.json').read_text())==edited
        assert get('/api/dashboard')[1]['config']==edited
        receive(other,lambda m:m.get('config_changed')==saved['revision'])
        assert 'another browser' in send(other,dict(op='save',epoch=initial['epoch'],revision=revision,config=config),'error')['error']
        assert json.loads((root/'dashboard.json').read_text())==edited
        print('PASS bounded layout validation, atomic save and conflicting edits',flush=True)
        for client in sockets:client.close()
        sockets=[]
        for _ in range(20):
            client=websocket.create_connection(f'ws://127.0.0.1:{port}/ws_dashboard',timeout=5,http_proxy_host=None)
            client.close() # exercise disconnect before the main loop services it
        time.sleep(.2)
        w=connect();send(w,dict(op='subscribe',values=[],histories=['wind_speed/5m']),'subscribed')
        recovered=get('/api/history?item=wind_speed&range=5m')[1];assert recovered['data']
        for client in sockets:client.close()
        sockets=[];proc.terminate();proc.wait(timeout=5)
        proc,port=start();restarted=get('/api/dashboard')[1];assert restarted['config']==edited
        assert restarted['epoch']!=initial['epoch']
        w=connect()
        assert 'restarted' in send(w,dict(op='save',epoch=initial['epoch'],revision=restarted['revision'],config=config),'error')['error']
        print('PASS immediate disconnects, resubscription and persistence across restart',flush=True)
    finally:
        for client in sockets:client.close()
        proc.terminate()
        try:proc.wait(timeout=5)
        except subprocess.TimeoutExpired:proc.kill();proc.wait()
