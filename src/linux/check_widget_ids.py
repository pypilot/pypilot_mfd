# Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.

"""Short widget references preserve labels, definitions, unused widgets and all aspects."""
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
widgets={'long_wind_reading':dict(type='numeric',item='wind_speed',label='My wind'),
         'w0':dict(type='numeric',item='depth'),
         'unused_battery_voltage':dict(type='numeric',item='battery_voltage',label='Spare voltage')}
config=dict(version=2,pages=[dict(id='probe',name='Widget probe',widgets=widgets,layouts=dict(
    landscape=dict(rows=1,cols=3,cells=['long_wind_reading',dict(widget='w0',width=.25),None]),
    portrait=dict(rows=3,cols=1,cells=[dict(widget='long_wind_reading',fill=True),None,'w0']),
    square=dict(rows=1,cols=2,cells=['long_wind_reading','w0'])))])

def receive(ws,predicate):
    deadline=time.monotonic()+6
    while time.monotonic()<deadline:
        value=json.loads(ws.recv())
        if predicate(value):return value
    raise AssertionError('No expected reply')

with tempfile.TemporaryDirectory(prefix='mfd-widget-ids-') as directory:
    root=Path(directory);(root/'dashboard.json').write_text(json.dumps(config))
    (root/'settings.json').write_text(json.dumps(dict(magic='3A61CF00',input_pypilot=False,input_signalk=False,
        output_signalk=False,input_nmea_pypilot=False,input_nmea_signalk=False,input_nmea_tcp_client=False,input_nmea_tcp_server=False)))
    with (root/'run.log').open('w') as log:
        process=subprocess.Popen([binary,'--no-sound','--no-mdns','--web-bind','127.0.0.1','--web-port','0',
            '--data-dir',str(root)],stdin=subprocess.DEVNULL,stdout=log,stderr=log)
    ws=None
    try:
        for _ in range(200):
            match=re.search(r'http://127\.0\.0\.1:(\d+)/',(root/'run.log').read_text())
            if match:break
            assert process.poll() is None;time.sleep(.025)
        assert match;url='http://127.0.0.1:'+match[1]
        def get():
            with urllib.request.urlopen(url+'/api/dashboard',timeout=5) as r:return json.load(r)
        state=get();p=state['config']['pages'][0]
        assert p['id']=='probe' and p['name']=='Widget probe'
        assert p['widgets']==dict(w1=widgets['long_wind_reading'],w0=widgets['w0'],w2=widgets['unused_battery_voltage'])
        assert p['layouts']['landscape']['cells']==['w1',dict(widget='w0',width=.25),None]
        assert p['layouts']['portrait']['cells']==[dict(widget='w1',fill=True),None,'w0']
        assert p['layouts']['square']['cells']==['w1','w0']
        assert json.loads((root/'dashboard.json').read_text())==config # Loading doesn't rewrite flash.
        ws=websocket.create_connection(url.replace('http:','ws:')+'/ws_dashboard',timeout=6,http_proxy_host=None)
        receive(ws,lambda m:m.get('hello'))
        def save(c):
            state=get();ws.send(json.dumps(dict(op='save',epoch=state['epoch'],revision=state['revision'],config=c)))
            reply=receive(ws,lambda m:m.get('saved') or 'error' in m);assert reply.get('saved'),reply
            result=get()['config'];assert result==json.loads((root/'dashboard.json').read_text());return result
        assert save(state['config'])==state['config']
        updated=copy.deepcopy(state['config']);q=updated['pages'][0]
        del q['widgets']['w2'] # An unused widget can be removed without renumbering others.
        q['widgets']['new_long_name']=dict(type='numeric',item='humidity',label='New humidity')
        q['layouts']['landscape']['cells'][2]='new_long_name'
        compact=save(updated);q=compact['pages'][0]
        assert q['widgets']['w0']==widgets['w0'] and q['widgets']['w1']==widgets['long_wind_reading']
        assert q['widgets']['w2']['label']=='New humidity' and q['layouts']['landscape']['cells'][2]=='w2'
        assert save(compact)==compact
        original=(root/'dashboard.json').read_bytes();blocked=root/('dashboard.json.tmp.'+str(process.pid));blocked.mkdir()
        changed=copy.deepcopy(compact);changed['pages'][0]['name']='Not saved'
        state=get();ws.send(json.dumps(dict(op='save',epoch=state['epoch'],revision=state['revision'],config=changed)))
        assert 'save' in receive(ws,lambda m:'error' in m)['error']
        assert (root/'dashboard.json').read_bytes()==original and get()['revision']==state['revision']
        blocked.rmdir()
        print('PASS compact IDs: mixed-ID collisions, unused definitions, labels, cross-aspect references, stable IDs and repeated saves')
        print('PASS real dashboard writer: staging failure preserves file, cache and revision')
    finally:
        if ws:ws.close()
        process.terminate()
        try:process.wait(timeout=5)
        except subprocess.TimeoutExpired:process.kill();process.wait()
