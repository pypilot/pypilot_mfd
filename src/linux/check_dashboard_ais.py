# Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.

"""AIS dashboard: real WebSocket subscriptions, saved ranges and NMEA input."""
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
preset=next(p for p in json.loads((here/'../data/dashboard-presets.json').read_text())['pages'] if p['id']=='display_v')

def receive(ws,predicate):
    deadline=time.monotonic()+6
    while time.monotonic()<deadline:
        message=json.loads(ws.recv())
        assert 'error' not in message,message
        if predicate(message):return message
    raise AssertionError('Missing AIS WebSocket message')

def sentence(body,prefix='$'):
    checksum=0
    for c in body:checksum^=ord(c)
    return f'{prefix}{body}*{checksum:02X}\r\n'

def position(mmsi,latitude,course,speed=10):
    bits=[0]*168
    for start,size,value in [(0,6,18),(8,30,mmsi),(46,10,round(speed*10)),(85,27,round(latitude*600000)),(112,12,course*10),(124,9,course)]:
        bits[start:start+size]=[(value>>i)&1 for i in range(size-1,-1,-1)]
    payload=''
    for i in range(0,168,6):
        n=sum(bits[i+j]<<(5-j) for j in range(6));payload+=chr(n+48+(8 if n>39 else 0))
    return sentence(f'AIVDM,1,1,,A,{payload},0','!')

with tempfile.TemporaryDirectory(prefix='mfd-dashboard-ais-') as directory:
    for mode,demo in [('rgb',True),('mono',True),('rgb',False)]:
        root=Path(directory)/f'{mode}-{demo}';root.mkdir()
        config=dict(version=2,pages=[copy.deepcopy(preset)])
        (root/'dashboard.json').write_text(json.dumps(config))
        (root/'settings.json').write_text(json.dumps(dict(magic='3A61CF00',input_usb=True,
            input_pypilot=False,pypilot_addr='',input_signalk=False,output_signalk=False,
            enabled_pages='V1',disabled_dashboard_pages='',show_status=False)))
        log=root/'run.log'
        with log.open('w') as output:
            args=[binary,'--headless','--'+mode,'--no-sound','--no-mdns','--web-bind','127.0.0.1',
                  '--web-port','0','--dashboard-page','display_v','--data-dir',str(root)]
            if demo:args+=['--demo']
            proc=subprocess.Popen(args,stdin=subprocess.PIPE,stdout=output,stderr=output,text=True)
        sockets=[]
        try:
            for _ in range(300):
                match=re.search(r'http://127\.0\.0\.1:(\d+)/',log.read_text())
                if match:break
                assert proc.poll() is None,log.read_text()
                time.sleep(.02)
            assert match,log.read_text()
            url='http://127.0.0.1:'+match[1]
            def get():
                with urllib.request.urlopen(url+'/api/dashboard',timeout=5) as r:return json.load(r)
            def connect():
                w=websocket.create_connection(url.replace('http:','ws:')+'/ws_dashboard',timeout=6,http_proxy_host=None)
                sockets.append(w);receive(w,lambda m:m.get('hello'));return w
            def subscribe(w,values):
                w.send(json.dumps(dict(op='subscribe',values=values,histories=[])))
                receive(w,lambda m:m.get('subscribed'))
            w=connect();subscribe(w,['ais'])
            if not demo:
                proc.stdin.write(sentence('GPRMC,120000.00,A,0000.0000,N,00000.0000,E,0.0,0.0,171126,,,A')+
                                 position(123456789,1/60,180)+position(234567890,2/60,0));proc.stdin.flush()
            first=receive(w,lambda m:len(m.get('ais',{}).get('targets',[]))==(4 if demo else 2))['ais']
            assert first.get('reset') or not demo,first
            assert all(t['distance']<=10 for t in first['targets'])
            assert len(first['tracks'])==(4 if demo else 2)
            assert all(len(t['points'])==1 for t in first['tracks'])
            if not demo:
                targets={t['mmsi']:t for t in first['targets']}
                assert 350<targets[123456789]['tcpa']<=360.1
                assert targets[234567890]['tcpa']<0
                print('PASS real NMEA/AIS input: own fix, targets and correct approaching/receding TCPA',flush=True)
                continue
            plain=connect();subscribe(plain,['wind_speed'])
            assert 'ais' not in receive(plain,lambda m:m.get('values'))
            changed=receive(w,lambda m:'ais' in m)['ais']
            assert not changed.get('reset') and changed['targets']
            old={t['mmsi']:(t['lat'],t['lon']) for t in first['targets']}
            assert any(old[t['mmsi']]!=(t['lat'],t['lon']) for t in changed['targets'])
            assert not changed['tracks'], 'Metadata updates must not resend history'
            if mode=='rgb':
                # Real wall-clock sampling: leave demo at its normal speed.
                deadline=time.monotonic()+20
                while time.monotonic()<deadline:
                    delta=receive(w,lambda m:'ais' in m)['ais']
                    if delta.get('tracks'):break
                assert len(delta['tracks'])==4
                initial={t['mmsi']:t['points'][0][0] for t in first['tracks']}
                for t in delta['tracks']:
                    assert not t.get('reset') and len(t['points'])==1
                    assert 15000<=t['points'][0][0]-initial[t['mmsi']]<16000
                print('PASS demo AIS history: real-time 15-second sampling and incremental WebSocket tracks',flush=True)
            subscribe(w,['wind_speed'])
            end=time.monotonic()+1.2
            while time.monotonic()<end:assert 'ais' not in json.loads(w.recv())
            w.close();w=connect();subscribe(w,['ais'])
            reset=receive(w,lambda m:m.get('ais',{}).get('reset'))['ais'];assert len(reset['targets'])==4
            if mode=='rgb':assert all(len(t['points'])>=2 for t in reset['tracks'])
            state=get()
            for invalid in [dict(range_nm=3),dict(range_nm='1'),dict(item='wind_speed')]:
                bad=copy.deepcopy(config);next(w for w in bad['pages'][0]['widgets'].values() if w['type']=='ais').update(invalid)
                w.send(json.dumps(dict(op='save',epoch=state['epoch'],revision=state['revision'],config=bad)))
                message=json.loads(w.recv())
                while 'error' not in message:message=json.loads(w.recv())
            next(w for w in config['pages'][0]['widgets'].values() if w['type']=='ais')['range_nm']=10
            w.send(json.dumps(dict(op='save',epoch=state['epoch'],revision=state['revision'],config=config)))
            receive(w,lambda m:m.get('saved'))
            assert get()['config']==config and json.loads((root/'dashboard.json').read_text())==config
            print(f'PASS {mode} AIS: initial snapshot, moving deltas, subscription isolation, unsubscribe/reconnect and range validation/save',flush=True)
        finally:
            for w in sockets:w.close()
            proc.terminate();proc.wait(timeout=5)

# Static positions make the framebuffer comparison independent of report timing.
# PageV's legacy landscape grid includes an empty second cell; the JSON template
# retains that geometry while using the very same native AIS widget.
with tempfile.TemporaryDirectory(prefix='mfd-ais-native-') as directory:
    for mode in ['rgb','mono']:
        for rotation in [0,1]:
            images=[]
            for dashboard in [False,True]:
                root=Path(directory)/f'{mode}-{rotation}-{dashboard}';root.mkdir()
                (root/'dashboard.json').write_text(json.dumps(dict(version=2,pages=[preset])))
                (root/'settings.json').write_text(json.dumps(dict(magic='3A61CF00',input_usb=True,
                    enabled_pages='V1',disabled_dashboard_pages='',show_status=False,cur_page=21,mirror=0)))
                args=[binary,'--headless','--'+mode,'--rotation',str(rotation),'--no-network','--no-web',
                      '--no-sound','--frames','2','--data-dir',str(root),'--screenshot',str(root/'frame.ppm')]
                if dashboard:args+=['--dashboard-page','display_v']
                result=subprocess.run(args,input=sentence('GPRMC,120000.00,A,0000.0000,N,00000.0000,E,0.0,0.0,171126,,,A')+
                                      position(123456789,.005,0,0),capture_output=True,text=True,timeout=15)
                assert result.returncode==0,result.stdout+result.stderr
                images.append((root/'frame.ppm').read_bytes())
            assert images[0]==images[1],(mode,rotation,'PageV and JSON native pixels differ')
        print('PASS',mode,'PageV/JSON AIS widget pixel parity in landscape and portrait',flush=True)
