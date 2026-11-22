# Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.

"""Exercise the real embedded assets and HTTP/WebSocket server, without a GUI."""
import contextlib
import gzip
import http.client
import json
import os
from pathlib import Path
import re
import socket
import subprocess
import tempfile
import time
import websocket

here = Path(__file__).resolve().parent
binary = os.environ.get('PYPILOT_MFD', str(here/'pypilot_mfd'))

def receive(ws, predicate, timeout=5):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        message = json.loads(ws.recv())
        if predicate(message): return message
    raise AssertionError('Expected WebSocket message was not received')

def wait_port(log, process):
    for _ in range(300):
        match = re.search(r'Web server listening on http://127\.0\.0\.1:(\d+)/', log.read_text())
        if match: return int(match[1])
        assert process.poll() is None, log.read_text()
        time.sleep(.02)
    raise AssertionError(log.read_text())

with tempfile.TemporaryDirectory(prefix='mfd-web-check.') as directory, contextlib.ExitStack() as stack:
    root = Path(directory)
    state = root/'state';state.mkdir()
    (state/'settings.json').write_text(json.dumps(dict(magic='3A61CF00',input_pypilot=False,pypilot_addr='',input_usb=True)))
    log = root/'run.log'
    output = stack.enter_context(log.open('w'))
    # Run from a directory containing no HTML/JS/CSS; assets must come from the binary.
    process = subprocess.Popen([binary,'--no-sound','--no-mdns','--demo',
        '--web-bind','127.0.0.1','--web-port','0','--run-for','50','--data-dir',str(state)],
        cwd=root, stdin=subprocess.PIPE,stdout=output,stderr=output)
    try:
        port = wait_port(log, process)
        def request(path, method='GET', body=None):
            connection = http.client.HTTPConnection('127.0.0.1',port,timeout=5)
            connection.request(method,path,body)
            response = connection.getresponse()
            result = response.status,dict(response.getheaders()),response.read()
            connection.close()
            return result
        assets = sorted(p for p in (here/'../data').iterdir() if p.suffix in ('.html','.js','.css','.json') or p.name=='favicon.ico')
        for asset in assets:
            status,headers,body = request('/'+asset.name+'?cache-test=1')
            assert status == 200 and headers['Content-Encoding'] == 'gzip', asset
            assert gzip.decompress(body) == asset.read_bytes(), asset
            assert len(body) == int(headers['Content-Length'])
        assert request('/')[2] == request('/index.html')[2]
        assert request('/mfd.html')[2] == request('/display.html')[2]
        status,headers,body = request('/index.html','HEAD')
        assert status == 200 and not body and int(headers['Content-Length']) > 0
        assert request('/missing')[0] == 404
        assert request('/../README')[0] == 404
        status,headers,body = request('/canonical.html')
        assert status == 302 and headers['Location'] == '/'
        assert request('/update','POST',b'not firmware')[0] == 501
        assert request('/index.html','POST',b'ignored')[0] == 405
        assert request('/ws')[0] == 400
        pages = request('/display_pages')[2].decode()
        assert "id='page1'" in pages and "id='page25'" in pages
        print('PASS embedded gzip assets, MIME/lengths, HEAD, redirects and unsupported routes',flush=True)

        def connect(path='/ws'):
            ws = websocket.create_connection(f'ws://127.0.0.1:{port}{path}',timeout=5,http_proxy_host=None)
            stack.callback(ws.close)
            return ws
        control = connect()
        initial = receive(control,lambda msg:'backlight' in msg)
        assert initial['magic'] == '3A61CF00'
        assert initial['color_scheme'] == 'dark' and 'contrast' not in initial
        assert initial['output_signalk_sources'] == ['wireless']
        info = receive(control,lambda msg:'ip_address' in msg)
        assert info['ip_address'] == '127.0.0.1'
        receive(control,lambda msg:'wifi_networks' in msg)
        second = connect()
        receive(second,lambda msg:'backlight' in msg)
        live = connect('/ws_data')
        values = receive(live,lambda msg:'GPS Speed' in msg)
        assert values['GPS Speed']['source'] == 'USB' and values['GPS Speed']['value'] > 0
        assert all(isinstance(v,dict) and set(v)=={'value','source','latency'} for v in values.values())
        # Preserve direct-instrument wind semantics: --demo fills display data,
        # not the ESP-NOW wind globals used by the existing wind webpage.
        wind = receive(control,lambda msg:'wind' in msg)['wind']
        assert wind['direction'] is None and wind['knots'] == 0
        control.send(json.dumps({'backlight':11,'enabled_dashboard_pages':'A,G','output_signalk_sources':['wireless', 'usb_host']}))
        receive(control,lambda msg:msg.get('backlight')==11)
        receive(second,lambda msg:msg.get('backlight')==11)
        saved = json.loads((state/'settings.json').read_text())
        assert saved['backlight'] == 11 and saved['enabled_dashboard_pages'] == 'A,G'
        assert saved['output_signalk_sources'] == ['wireless', 'usb_host']
        before_obsolete=(state/'settings.json').read_bytes()
        for name in ('anchor_alarm','course_alarm','weather_alarm_pressure',
                     'weather_alarm_pressure_rate','weather_alarm_lightning','depth_alarm','depth_alarm_rate'):
            control.send(json.dumps({name:False,'weather_alarm_min_pressure':980,
                                     'backlight':19,'command':'set backlight 20'}))
            error=receive(control,lambda msg:'error' in msg)
            assert 'Obsolete alarm settings format' in error['error']
        assert (state/'settings.json').read_bytes()==before_obsolete
        control.send('{}')
        unchanged=receive(control,lambda msg:'backlight' in msg)
        assert unchanged['backlight']==11 and unchanged['weather_alarm_min_pressure']==0
        print('PASS obsolete alarm web messages rejected before thresholds, commands or settings writes',flush=True)
        pages = request('/display_pages')[2].decode()
        assert "id='page1' checked" in pages and "id='page7' checked" in pages and "id='pageB' checked" not in pages
        for invalid in ('{broken','[]','null','{"command":7}','{"transmitters":false}',
                        '{"transmitters":{"wind":[]}}','{"transmitters":{"wind":{"00:11:22:33:44:55":null}}}'):
            control.send(invalid)
            receive(control,lambda msg:'error' in msg)
        # Fragmentation and interleaved control frames are handled by Beast.
        control.send_frame(websocket.ABNF.create_frame('{"backlight":',websocket.ABNF.OPCODE_TEXT,fin=0))
        control.ping('test')
        control.send_frame(websocket.ABNF.create_frame('7}',websocket.ABNF.OPCODE_CONT,fin=1))
        receive(control,lambda msg:msg.get('backlight')==7)
        control.send(json.dumps({'command':'set color_scheme day'}))
        receive(control,lambda msg:msg.get('color_scheme')=='day')
        print('PASS WebSocket snapshots, live data, shared settings/commands, persistence and fragmented messages',flush=True)

        # A partial HTTP header must not block other requests or UI/console work.
        slow = stack.enter_context(socket.create_connection(('127.0.0.1',port),timeout=3))
        slow.sendall(b'GET / HTTP/1.1\r\nHost: local')
        assert request('/styles.css')[0] == 200
        process.stdin.write(b'set color_scheme sky\n');process.stdin.flush()
        time.sleep(.3)
        restarted = connect()
        assert receive(restarted,lambda msg:'color_scheme' in msg)['color_scheme']=='sky'
        for _ in range(12):
            ws = connect('/ws_data');receive(ws,lambda msg:'GPS Speed' in msg);ws.close()
        oversized = connect()
        oversized.send('x'*17000)
        for _ in range(20):
            frame = oversized.recv_frame()
            if frame.opcode == websocket.ABNF.OPCODE_CLOSE:
                assert int.from_bytes(frame.data[:2], 'big') == 1009
                break
        else: raise AssertionError('Oversized message was not closed')
        oversized.close()
        control.send('{"backlight":8}')
        receive(control,lambda msg:msg.get('backlight')==8)
        print('PASS slow HTTP peer, concurrent console, repeated reconnects and message limits',flush=True)
        # Leave sockets open during shutdown: exit must join the worker promptly.
        process.stdin.write(b'quit\n');process.stdin.flush()
        process.wait(timeout=5)
        assert process.returncode == 0, log.read_text()
        print('PASS clean shutdown with active HTTP/WebSocket clients',flush=True)
    finally:
        if process.poll() is None: process.kill();process.wait()
        process.stdin.close()
    # Restart without a listener and verify saved web changes survived.
    result = subprocess.run([binary,'--no-sound','--no-mdns','--no-web','--run-for','.3',
        '--data-dir',str(state)],input='get backlight\nget color_scheme\n',text=True,capture_output=True,timeout=5)
    assert result.returncode == 0 and '\n8\n' in result.stdout and '\nsky\n' in result.stdout
    assert 'Web server listening' not in result.stderr
    print('PASS saved settings after restart and --no-web',flush=True)
