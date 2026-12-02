# Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.

"""Dashboard-first, input-only pypilot service, exercising real HTTP and sockets."""
import contextlib
import gzip
import http.client
import json
import os
from pathlib import Path
import re
import pty
import select
import signal
import socket
import subprocess
import tempfile
import time
import termios
import websocket

here=Path(__file__).resolve().parent
binary=os.environ.get('PYPILOT_MFD',str(here/'pypilot_mfd'))
blocked=['input_usb','output_usb','input_usb_host','output_usb_host','input_rs422_1','output_rs422_1',
         'input_rs422_2','output_rs422_2','output_nmea_pypilot','input_nmea_signalk','output_nmea_signalk',
         'input_nmea_tcp_client','output_nmea_tcp_client','input_nmea_tcp_server','output_nmea_tcp_server',
         'input_signalk','output_signalk']

def receive(ws,predicate):
    deadline=time.monotonic()+6
    while time.monotonic()<deadline:
        message=json.loads(ws.recv())
        if predicate(message):return message
    raise AssertionError('Expected message not received')

def start(root,*options):
    with (root/'run.log').open('w') as log:
        process=subprocess.Popen([binary,'--pypilot-service','--web-bind','127.0.0.1','--web-port','0',
            '--data-dir',str(root),*options],stdin=subprocess.PIPE,stdout=log,stderr=log,text=True)
    for _ in range(200):
        match=re.search(r'http://127\.0\.0\.1:(\d+)/',(root/'run.log').read_text())
        if match:return process,int(match[1])
        assert process.poll() is None,(root/'run.log').read_text();time.sleep(.025)
    process.terminate();process.wait();raise AssertionError('Service did not start')

def stop(process):
    if process.poll() is None:
        process.terminate();process.wait(timeout=5)
    assert process.returncode==0

def get(port,path):
    conn=http.client.HTTPConnection('127.0.0.1',port,timeout=5);conn.request('GET',path)
    response=conn.getresponse();body=response.read();headers=dict(response.getheaders());status=response.status;conn.close()
    if headers.get('Content-Encoding')=='gzip':body=gzip.decompress(body)
    return status,headers,body

def connect(port,path):return websocket.create_connection(f'ws://127.0.0.1:{port}{path}',timeout=6,http_proxy_host=None)
def sentence(body):
    checksum=0
    for c in body:checksum^=ord(c)
    return f'${body}*{checksum:02X}\r\n'.encode()

def check_precision(port, native, nmea):
    with contextlib.ExitStack() as clients:
        sockets = []
        for digits in [0, 1, 2, None]:
            ws = clients.enter_context(contextlib.closing(connect(port, '/ws_dashboard')))
            sub = dict(op='subscribe', values=['heading'], histories=[])
            if digits is not None:
                sub['precision'] = {'heading': digits}
            ws.send(json.dumps(sub))
            receive(ws, lambda m: m.get('subscribed'))
            sockets.append(ws)

        def next_heading(ws):
            return receive(ws, lambda m: 'heading' in m.get('values', {}))['values']['heading']

        # Use the full-precision subscriber as a barrier for each sampling pass.
        # A spurious update to a coarse client remains queued and fails its next check.
        native.sendall(b'imu.heading_lowpass=100\n')
        for ws in sockets:
            receive(ws, lambda m: m.get('values', {}).get('heading', {}).get('value') == 100)
        for value, changed in [(100.004, [3]), (100.016, [2, 3]), (100.16, [1, 2, 3]),
                               (100.8, [0, 1, 2, 3])]:
            native.sendall(f'imu.heading_lowpass={value}\n'.encode())
            for index in changed:
                assert abs(next_heading(sockets[index])['value'] - value) < .00001
        # Invalid precision must leave the working subscription intact.
        for bad in [{'heading': -1}, {'heading': 9}, {'unused': 0}, {'heading': 'speed'}]:
            sockets[0].send(json.dumps(dict(op='subscribe', values=['heading'], histories=[], precision=bad)))
            receive(sockets[0], lambda m: 'error' in m)
        for ws in sockets:
            assert next_heading(ws) == {'source': ''}  # upstream heading expired
        nmea.sendall(sentence('IIHDM,100.8,M'))
        for ws in sockets:
            assert next_heading(ws)['source'] == 'NMEA'
        native.sendall(b'imu.heading_lowpass=100.8\n')
        for ws in sockets:
            assert next_heading(ws)['source'] == 'PY'  # same value, different source
        sockets[0].send('{"op":"ping"}')
        receive(sockets[0], lambda m: m.get('pong') is True)
        coarse, raw = sockets[0], sockets[-1]
        for ws, precision in [(coarse, {'wind_speed': 'speed'}), (raw, {})]:
            ws.send(json.dumps(dict(op='subscribe', values=['wind_speed'], histories=[], precision=precision)))
            receive(ws, lambda m: m.get('subscribed'))
        speed = lambda m: m.get('values', {}).get('wind_speed', {}).get('value')
        native.sendall(b'wind.speed=9.94\n')
        for ws in (coarse, raw):
            receive(ws, lambda m: speed(m) is not None and abs(speed(m) - 9.94) < .00001)
        for value, changed in [(9.96, True), (9.97, False), (10.01, True), (10.4, False), (10.6, True)]:
            native.sendall(f'wind.speed={value}\n'.encode())
            for ws in ([raw, coarse] if changed else [raw]):
                msg = receive(ws, lambda m: speed(m) is not None)
                assert abs(speed(msg) - value) < .00001
    print('PASS dashboard precision: independent whole/tenth/hundredth/raw clients, expiry, recovery, source change and heartbeat',flush=True)

with tempfile.TemporaryDirectory(prefix='mfd-service-') as directory:
    root=Path(directory);fresh=root/'fresh';fresh.mkdir()
    # Fresh mode needs no X server, defaults to localhost, and enables both inputs.
    process,port=start(fresh)
    try:
        with contextlib.closing(connect(port,'/ws')) as control:
            settings=receive(control,lambda m:'input_pypilot' in m)
            assert settings['pypilot_addr']=='127.0.0.1'
            assert settings['input_pypilot'] and settings['input_nmea_pypilot']
            assert all(settings[k] is False for k in blocked)
            status,headers,home=get(port,'/');assert status==200 and headers['Content-Encoding']=='gzip'
            assert home==get(port,'/dashboard.html')[2] and b'/dashboard.js' in home
            status,headers,config=get(port,'/index.html');assert status==200 and headers['Content-Encoding']=='gzip'
            assert config==get(port,'/pypilot-service.html')[2]
            assert set(re.findall(rb'type="checkbox" id="([^"]+)"',config))=={b'input_pypilot',b'input_nmea_pypilot'}
            assert b'Wired Data' not in config and b'output_' not in config and b'Signal K' not in config
            for path in ('/mfd.html','/display.html','/alarms.html','/data.html','/update.html'):
                assert get(port,path)[2]==home,path
            assert json.loads(get(port,'/api/dashboard')[2])['pypilot_service'] is True
            control.send(json.dumps(dict(input_pypilot=False,input_nmea_pypilot=False)))
            receive(control,lambda m:m.get('input_pypilot') is False and m.get('input_nmea_pypilot') is False)
        stop(process)
        process,port=start(fresh,'--pypilot','127.0.0.1')
        with contextlib.closing(connect(port,'/ws')) as control:
            settings=receive(control,lambda m:'input_pypilot' in m)
            assert not settings['input_pypilot'] and not settings['input_nmea_pypilot']
        stop(process)
    finally:
        if process.poll() is None:process.terminate();process.wait(timeout=5)
    print('PASS service routes: embedded dashboard home, minimal input config, localhost defaults, saved switches and no LCD',flush=True)

    # An alternate loopback address avoids disturbing a local real pypilot.
    with contextlib.ExitStack() as stack:
        listeners=[]
        for listen_port in (23322,20220):
            server=stack.enter_context(socket.socket());server.setsockopt(socket.SOL_SOCKET,socket.SO_REUSEADDR,1)
            server.bind(('127.0.0.23',listen_port));server.listen(2);server.settimeout(6);listeners.append(server)
        data=root/'data';data.mkdir()
        (data/'settings.json').write_text(json.dumps(dict(magic='3A61CF00',input_pypilot=True,input_nmea_pypilot=True,
            pypilot_addr='192.0.2.1',**{k:True for k in blocked})))
        process,port=start(data,'--pypilot','127.0.0.23')
        try:
            assert not select.select(listeners,[],[],1.1)[0], 'Idle service opened input sockets'
            with contextlib.closing(connect(port,'/ws_dashboard')) as dashboard:
                receive(dashboard,lambda m:m.get('hello')==1)
                first_native=stack.enter_context(listeners[0].accept()[0])
                first_nmea=stack.enter_context(listeners[1].accept()[0])
                first_native.settimeout(3);first_nmea.settimeout(3)
            while first_native.recv(8192):pass
            assert first_nmea.recv(8192)==b''
            control=stack.enter_context(contextlib.closing(connect(port,'/ws')))
            native=stack.enter_context(listeners[0].accept()[0]);nmea=stack.enter_context(listeners[1].accept()[0])
            native.settimeout(5);nmea.settimeout(5)
            settings=receive(control,lambda m:'input_pypilot' in m)
            assert settings['pypilot_addr']=='127.0.0.23' and all(settings[k] is False for k in blocked)
            live=stack.enter_context(contextlib.closing(connect(port,'/ws_data')))
            native.sendall(b'imu.heading_lowpass=123\n')
            nmea.sendall(sentence('IIMWV,40,R,12.5,N,A'))
            values=receive(live,lambda m:m.get('Wind Speed',{}).get('value')==12.5 and m.get('Compass Heading',{}).get('value')==123)
            assert values['Compass Heading']['source']=='PY' and values['Wind Speed']['source']=='NMEA',values
            assert 'watch=' in native.recv(8192).decode()
            check_precision(port, native, nmea)
            control.send(json.dumps({k:True for k in blocked}))
            settings=receive(control,lambda m:'input_usb' in m)
            assert all(settings[k] is False for k in blocked)
            control.send(json.dumps(dict(input_pypilot=False,input_nmea_pypilot=False)))
            receive(control,lambda m:m.get('input_pypilot') is False)
            while native.recv(8192):pass
            assert nmea.recv(8192)==b''
            stop(process)
        finally:
            if process.poll() is None:process.terminate();process.wait(timeout=5)
        alarms=root/'alarms';alarms.mkdir()
        (alarms/'settings.json').write_text(json.dumps(dict(magic='3A61CF00',input_pypilot=True,
            input_nmea_pypilot=True,pypilot_alarm_fault=True)))
        process,_=start(alarms,'--pypilot','127.0.0.23')
        try:
            for listener in listeners:
                with contextlib.closing(listener.accept()[0]):pass
        finally:
            stop(process)
    print('PASS idle service: inputs wake for a browser, disconnect on close, reconnect on reopen, and stay active for alarms',flush=True)
    print('PASS service data: shared native/NMEA clients receive values; unsupported saved/API transports remain off; disabling inputs disconnects',flush=True)

    for extra in (['--rgb'],['--mono'],['--signalk','localhost'],['--nmea','localhost:20220']):
        run=subprocess.run([binary,'--pypilot-service',*extra,'--data-dir',str(root/'invalid')],input='',capture_output=True,text=True,timeout=5)
        assert run.returncode!=0 and '--pypilot-service' in run.stderr,(extra,run.stderr)
    print('PASS incompatible LCD and alternate-input switches are reported',flush=True)

    # Service mode leaves terminals alone and ignores stdin, even with demo.
    terminal_state=root/'terminal';terminal_state.mkdir()
    master,slave=pty.openpty();attributes=termios.tcgetattr(slave)
    with (terminal_state/'run.log').open('w') as log:
        process=subprocess.Popen([binary,'--pypilot-service','--demo','--no-mdns',
            '--web-bind','127.0.0.1','--web-port','0','--data-dir',str(terminal_state)],
            stdin=slave,stdout=slave,stderr=log)
    try:
        for _ in range(200):
            match=re.search(r'http://127\.0\.0\.1:(\d+)/',(terminal_state/'run.log').read_text())
            if match:break
            assert process.poll() is None;time.sleep(.025)
        assert match;port=int(match[1])
        with contextlib.closing(connect(port,'/ws_data')) as live:
            receive(live,lambda m:m.get('Wind Speed',{}).get('value',0)>0)
        assert termios.tcgetattr(slave)==attributes
        os.write(master,b'quit\n')
        time.sleep(.15);assert process.poll() is None,'Service consumed a console command'
        os.set_blocking(master,False);output=b''
        while True:
            try:output+=os.read(master,8192)
            except BlockingIOError:break
        assert b'> ' not in output and b'\x1b[' not in output,output
        process.send_signal(signal.SIGINT);process.wait(timeout=5);assert process.returncode==0
        assert termios.tcgetattr(slave)==attributes
        assert not (terminal_state/'console.history').exists()
    finally:
        if process.poll() is None:process.terminate();process.wait(timeout=5)
        os.close(master);os.close(slave)
    print('PASS service demo: live readings, no linenoise/prompt/history/stdin handling, terminal unchanged and SIGINT exits',flush=True)
