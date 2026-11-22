# Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.

"""Console dashboard edits, browser conflict checks, compact storage and colors."""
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

def widget(page,item):
    return next(w for w in page['widgets'].values() if w['item']==item)

def receive(ws,predicate):
    deadline=time.monotonic()+6
    while time.monotonic()<deadline:
        message=json.loads(ws.recv())
        if predicate(message):return message
    raise AssertionError('Expected dashboard reply not received')

with tempfile.TemporaryDirectory(prefix='mfd-dashboard-actions-') as directory:
    root=Path(directory)
    config=copy.deepcopy(defaults)
    config['pages'][0].update(id='older_a',builtin='display_a',name='Edited A')
    widget(config['pages'][0],'wind_angle')['label']='Custom angle'
    for name in ('Alpha','Beta'):
        page=copy.deepcopy(defaults['pages'][1]);page.update(id=name.lower(),name=name,builtin='')
        config['pages'].append(page)
    (root/'dashboard.json').write_text(json.dumps(config))
    (root/'settings.json').write_text(json.dumps(dict(magic='3A61CF00',wifi_channel=6,
        input_pypilot=False,input_signalk=False,output_signalk=False,input_nmea_pypilot=False,
        input_nmea_signalk=False,input_nmea_tcp_client=False,input_nmea_tcp_server=False,
        disabled_dashboard_pages='older_a',dashboard_navigation_v2=True,cur_page=1)))
    log=root/'run.log'
    with log.open('w') as out:
        proc=subprocess.Popen([binary,'--rgb','--headless','--no-sound','--no-mdns',
            '--web-bind','127.0.0.1','--web-port','0','--data-dir',str(root)],
            stdin=subprocess.PIPE,stdout=out,stderr=out,text=True)
    ws=None
    try:
        for _ in range(200):
            match=re.search(r'http://127\.0\.0\.1:(\d+)/',log.read_text())
            if match:break
            assert proc.poll() is None,log.read_text();time.sleep(.025)
        assert match
        url='http://127.0.0.1:'+match[1]
        def get():
            with urllib.request.urlopen(url+'/api/dashboard',timeout=5) as r:return json.load(r)
        def command(line):
            offset=len(log.read_text())
            proc.stdin.write(line+'\nget wifi_channel\n');proc.stdin.flush()
            for _ in range(200):
                text=log.read_text()[offset:]
                if re.search(r'^6$',text,re.M):return text[:text.rfind('6\n')].strip()
                assert proc.poll() is None,log.read_text();time.sleep(.025)
            raise AssertionError(('Command timeout',line,log.read_text()))
        ws=websocket.create_connection(url.replace('http:','ws:')+'/ws_dashboard',timeout=6,http_proxy_host=None)
        receive(ws,lambda m:m.get('hello'))
        before=get()
        help_text=command('dashboard help');assert help_text==command('help dashboard')
        assert 'restore' in help_text and 'delete' in help_text
        assert 'Usage:' in command('dashboard A d')
        assert get()['config']==before['config']
        assert command('dashboard A r')=='Restored A Wind gauges with stats'
        state=get();restored=state['config']['pages'][0]
        assert restored=={**defaults['pages'][0], 'id':'older_a','builtin':'display_a'}
        assert 'older_a' in state['page_selection']['disabled']
        assert state['revision']>before['revision']
        receive(ws,lambda m:m.get('config_changed')==state['revision'])
        ws.send(json.dumps(dict(op='save',epoch=before['epoch'],revision=before['revision'],config=before['config'])))
        assert 'Reload' in receive(ws,lambda m:'error' in m)['error']
        assert 'Only built-in' in command('dashboard AA restore')
        assert 'not deleted' in command('dashboard A del')
        assert command('dashboard AA')=='Selected AA Alpha'
        assert command('dashboard AA del')=='Deleted AA Alpha'
        assert command('dashboard AA')=='Selected AA Beta'
        assert command('dashboard AA delete')=='Deleted AA Beta'
        assert len(get()['config']['pages'])==26
        assert command('dashboard A di')=='Disabled A Wind gauges with stats'
        assert command('dashboard A')=='Selected A Wind gauges with stats'
        assert command('dashboard A restore')=='Restored A Wind gauges with stats'
        assert 'older_a' not in get()['page_selection']['disabled']
        print('PASS restore/delete prefixes, shared help, one-line replies, built-in protection and immediate page refresh',flush=True)
        print('PASS browser observes console edits; stale drafts rejected; restored IDs/enabled state retained',flush=True)

        state=get();clean=copy.deepcopy(state['config'])
        # Optional null properties disappear, but empty grid positions survive.
        mode=widget(clean['pages'][22],'pypilot_mode')
        mode.update(label='',width=None,height=None,unused=None,text_color='red')
        clean['pages'][22]['layouts']['landscape']['cells'][0]['cells'][0]=None
        numeric=widget(clean['pages'][11],'gps_speed')
        numeric.update(label='GPS Speed',text_color='green')
        clean['unused']=None
        ws.send(json.dumps(dict(op='save',epoch=state['epoch'],revision=state['revision'],config=clean)))
        receive(ws,lambda m:m.get('saved'))
        saved=get()['config'];disk=json.loads((root/'dashboard.json').read_text())
        assert saved==disk
        mode=widget(saved['pages'][22],'pypilot_mode')
        assert mode['text_color']=='red' and not any(k in mode for k in ('label','width','height','unused'))
        assert widget(saved['pages'][11],'gps_speed')['text_color']=='green'
        assert 'label' not in widget(saved['pages'][11],'gps_speed')
        assert saved['pages'][22]['layouts']['landscape']['cells'][0]['cells'][0] is None
        assert 'unused' not in saved
        bad=copy.deepcopy(saved);widget(bad['pages'][22],'pypilot_mode')['text_color']='ultraviolet'
        state=get();ws.send(json.dumps(dict(op='save',epoch=state['epoch'],revision=state['revision'],config=bad)))
        receive(ws,lambda m:'error' in m)
        assert get()['config']==saved
        widget(saved['pages'][22],'pypilot_mode')['text_color']='white'
        ws.send(json.dumps(dict(op='save',epoch=state['epoch'],revision=state['revision'],config=saved)))
        receive(ws,lambda m:m.get('saved'))
        assert 'text_color' not in widget(get()['config']['pages'][22],'pypilot_mode')
        # Semantic roles replace literal color names for new widgets, while
        # the legacy values above remain readable. Surface-specific roles
        # cannot be used as ordinary text (their AA ramp has another backing).
        state=get();roles=copy.deepcopy(state['config'])
        widget(roles['pages'][22],'pypilot_mode')['text_color']='alert'
        ws.send(json.dumps(dict(op='save',epoch=state['epoch'],revision=state['revision'],config=roles)))
        receive(ws,lambda m:m.get('saved'))
        assert widget(get()['config']['pages'][22],'pypilot_mode')['text_color']=='alert'
        state=get();bad=copy.deepcopy(state['config'])
        widget(bad['pages'][22],'pypilot_mode')['text_color']='heading_text'
        ws.send(json.dumps(dict(op='save',epoch=state['epoch'],revision=state['revision'],config=bad)))
        receive(ws,lambda m:'error' in m)
        widget(roles['pages'][22],'pypilot_mode')['text_color']='text'
        ws.send(json.dumps(dict(op='save',epoch=state['epoch'],revision=state['revision'],config=roles)))
        receive(ws,lambda m:m.get('saved'))
        assert 'text_color' not in widget(get()['config']['pages'][22],'pypilot_mode')
        print('PASS legacy colors and semantic roles persist, invalid roles rejected, automatic labels/null properties/default text omitted',flush=True)
    finally:
        if ws:ws.close()
        proc.terminate()
        try:proc.wait(timeout=5)
        except subprocess.TimeoutExpired:proc.kill();proc.wait()
    for mode in ('rgb','mono'):
        state=root/mode;state.mkdir()
        (state/'settings.json').write_text(json.dumps(dict(magic='3A61CF00',show_status=False)))
        run=subprocess.run([str(here/'../tests/testdisplaypages'),mode,str(state),'0','0'],
            env={**os.environ,'MFD_CHECK_TEXT_COLORS':'1'},input='',capture_output=True,text=True,timeout=20)
        assert run.returncode==0,run.stdout+run.stderr
        print('\n'.join(line for line in run.stdout.splitlines() if line.startswith('PASS')),flush=True)
