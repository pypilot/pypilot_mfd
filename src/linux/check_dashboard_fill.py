# Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.

"""Fill defaults, v1 migration, placement overrides, compact saves and reloads."""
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

def receive(ws,predicate):
    deadline=time.monotonic()+6
    while time.monotonic()<deadline:
        value=json.loads(ws.recv())
        if predicate(value):return value
    raise AssertionError('No expected reply')

def no_false(v):
    if isinstance(v,dict):
        assert v.get('fill') is not False
        for item in v.values():no_false(item)
    elif isinstance(v,list):
        for item in v:no_false(item)

widgets=dict(gauge=dict(type='gauge',item='gps_heading'),number=dict(type='numeric',item='gps_speed'),
             shared=dict(type='numeric',item='depth',fill=True),
             heading=dict(type='pypilot',item='pypilot_heading'),mode=dict(type='pypilot',item='pypilot_mode'))
landscape=dict(rows=2,cols=3,cells=['gauge','number',dict(widget='shared',fill=False),'heading','mode',None])
portrait=dict(rows=3,cols=2,cells=['gauge','number','shared','heading','mode',None])
square=dict(rows=1,cols=1,fill=False,cells=[dict(rows=3,cols=2,fill=False,cells=copy.deepcopy(portrait['cells']))])
config=dict(version=1,pages=[dict(id='probe',name='Fill probe',widgets=widgets,
                                layouts=dict(landscape=landscape,portrait=portrait,square=square))])
with tempfile.TemporaryDirectory(prefix='mfd-fill-check-') as directory:
    root=Path(directory);(root/'dashboard.json').write_text(json.dumps(config))
    (root/'settings.json').write_text(json.dumps(dict(magic='3A61CF00',input_pypilot=False,input_signalk=False,
        output_signalk=False,input_nmea_pypilot=False,input_nmea_signalk=False,input_nmea_tcp_client=False,
        input_nmea_tcp_server=False,show_status=False,dashboard_navigation_v2=True)))
    def start():
        with (root/'run.log').open('w') as log:
            process=subprocess.Popen([binary,'--rgb','--headless','--no-sound','--no-mdns',
                '--web-bind','127.0.0.1','--web-port','0','--data-dir',str(root),
                '--dump-dashboard',str(root/'geometry.json')],stdin=subprocess.PIPE,stdout=log,stderr=log,text=True)
        for _ in range(200):
            match=re.search(r'http://127\.0\.0\.1:(\d+)/',(root/'run.log').read_text())
            if match:return process,'http://127.0.0.1:'+match[1]
            assert process.poll() is None;time.sleep(.025)
        raise AssertionError('No web listener')
    proc,url=start();ws=None
    def get():
        with urllib.request.urlopen(url+'/api/dashboard',timeout=5) as r:return json.load(r)
    try:
        state=get();migrated=state['config'];assert migrated['version']==2;no_false(migrated)
        p=migrated['pages'][0];land=p['layouts']['landscape'];port=p['layouts']['portrait']
        assert land['fill'] is True and port['fill'] is True
        assert land['cells'][0]['fill'] is True and land['cells'][1]=='w1'
        assert land['cells'][2]=={'widget':'w2'} and port['cells'][2]['fill'] is True
        assert land['cells'][3]['fill'] is True and land['cells'][4]=='w4'
        assert 'fill' not in p['layouts']['square'] and 'fill' not in p['layouts']['square']['cells'][0]
        assert all('fill' not in w for w in p['widgets'].values())
        assert json.loads((root/'dashboard.json').read_text())==config # Loading doesn't wear flash.
        ws=websocket.create_connection(url.replace('http:','ws:')+'/ws_dashboard',timeout=6,http_proxy_host=None)
        receive(ws,lambda m:m.get('hello'))
        def save(c):
            state=get();ws.send(json.dumps(dict(op='save',epoch=state['epoch'],revision=state['revision'],config=c)))
            reply=receive(ws,lambda m:m.get('saved') or 'error' in m);assert reply.get('saved'),reply
            return get()['config']
        assert save(migrated)==migrated
        assert json.loads((root/'dashboard.json').read_text())==migrated
        print('PASS v1 implicit defaults and explicit false overrides preserved; v2 saves omit false and shared fill defaults',flush=True)
        # In version 2 no widget type, including gauges/pypilot heading, expands
        # implicitly. Explicit false inputs canonicalize to the same document.
        compact=copy.deepcopy(migrated)
        def strip_fill(v):
            if isinstance(v,dict):
                v.pop('fill',None)
                for child in v.values():strip_fill(child)
            elif isinstance(v,list):
                for child in v:strip_fill(child)
        strip_fill(compact)
        explicit=copy.deepcopy(compact)
        explicit['pages'][0]['layouts']['landscape']['fill']=False
        explicit['pages'][0]['layouts']['landscape']['cells'][0]['fill']=False
        assert save(explicit)==compact
        ws.close();ws=None
        proc.stdin.write('quit\n');proc.stdin.flush();proc.wait(timeout=5)
        geometry=json.loads((root/'geometry.json').read_text())['pages'][0]['grid']
        def not_expanding(node):
            if node is None:return
            assert node['expanding'] is False,node
            for child in node.get('cells',[]):not_expanding(child)
        not_expanding(geometry)
        proc,url=start();assert get()['config']==compact
        print('PASS omitted/false fill agree on native grids and all widget types; compact defaults survive restart',flush=True)
    finally:
        if ws:ws.close()
        if proc.poll() is None:
            proc.terminate()
            try:proc.wait(timeout=5)
            except subprocess.TimeoutExpired:proc.kill();proc.wait()
