# Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.

"""Exercise access approval and serial forwarding against a local Signal K peer."""
import base64
import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import math
import os
import queue
from pathlib import Path
import socket
import struct
import subprocess
import tempfile
import threading
import time
from datetime import datetime, timezone

binary = os.environ.get('PYPILOT_MFD', str(Path(__file__).resolve().parent/'pypilot_mfd'))
lock = threading.Lock()
stop = threading.Event()
phase = 'pending'
requests = []
access_checks = []
connections = []
updates = []
closed_generation = 0
valid_token = 'test-token'


def frame(value):
    data = json.dumps(value).encode()
    return b'\x81' + (bytes([len(data)]) if len(data) < 126 else b'\x7e' + struct.pack('!H', len(data))) + data


def decoded(buffer):
    while len(buffer) >= 2:
        op, size = buffer[0] & 15, buffer[1] & 127
        pos = 2
        if size == 126:
            if len(buffer) < 4: break
            size = struct.unpack('!H', buffer[2:4])[0]; pos = 4
        elif size == 127:
            if len(buffer) < 10: break
            size = struct.unpack('!Q', buffer[2:10])[0]; pos = 10
        assert size < 65536
        masked = buffer[1] & 128
        if len(buffer) < pos + (4 if masked else 0) + size: break
        mask = buffer[pos:pos+4] if masked else b'\x00'*4
        pos += 4 if masked else 0
        body = bytes(v ^ mask[i % 4] for i, v in enumerate(buffer[pos:pos+size]))
        del buffer[:pos+size]
        if op == 1: yield json.loads(body)


class Handler(BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'
    def handle(self):
        try: super().handle()
        except ConnectionResetError: pass # A cancelled HTTP/WS attempt is normal on a settings change.
    def log_message(self, *args): pass
    def reply(self, code, value):
        body = json.dumps(value).encode()
        self.send_response(code); self.send_header('Content-Length', str(len(body)))
        self.send_header('Content-Type', 'application/json'); self.end_headers()
        self.wfile.write(body)
    def do_POST(self):
        assert self.path == '/signalk/v1/access/requests'
        assert self.headers['Content-Type'] == 'application/json'
        body = json.loads(self.rfile.read(int(self.headers['Content-Length'])))
        assert body['description'] == 'pypilot_mfd' and body['permissions'] == 'readwrite'
        with lock:
            requests.append(body)
            number = len(requests)
        self.reply(202, {'state':'PENDING', 'href':f'/signalk/v1/requests/{number}'})
    def do_GET(self):
        if self.path == '/signalk':
            self.reply(200, {'endpoints':{'v1':{'signalk-ws':f'ws://127.0.0.1:{self.server.server_port}/stream'}}})
            return
        if self.path.startswith('/signalk/v1/requests/'):
            access_checks.append((self.path, phase))
            if phase == 'pending': self.reply(200, {'state':'PENDING'})
            else:
                access = {'permission':'APPROVED' if phase == 'approved' else 'DENIED'}
                if phase == 'approved': access['token'] = valid_token
                self.reply(200, {'state':'COMPLETED', 'accessRequest':access})
            return
        assert self.path == '/stream?subscribe=none', self.path
        authorization = self.headers.get('Authorization', '')
        if authorization and authorization != 'Bearer ' + valid_token:
            self.reply(403, {'error':'revoked'})
            return
        accept = base64.b64encode(hashlib.sha1((self.headers['Sec-WebSocket-Key']+'258EAFA5-E914-47DA-95CA-C5AB0DC85B11').encode()).digest()).decode()
        self.send_response(101); self.send_header('Upgrade','websocket'); self.send_header('Connection','Upgrade')
        self.send_header('Sec-WebSocket-Accept', accept); self.end_headers()
        record = {'authorized':bool(authorization), 'active':True, 'messages':[]}
        with lock: connections.append(record)
        own_generation = closed_generation
        try:
            def stamp(): return datetime.now(timezone.utc).isoformat().replace('+00:00','Z')
            self.connection.sendall(frame({'self':'vessels.test','timestamp':stamp()}))
            self.connection.settimeout(.05)
            buffer = bytearray()
            while not stop.is_set() and own_generation == closed_generation:
                try:
                    data = self.connection.recv(8192)
                    if not data: break
                    buffer.extend(data)
                    for message in decoded(buffer):
                        with lock:
                            record['messages'].append(message)
                            if 'updates' in message:
                                assert record['authorized'], 'Unauthenticated output'
                                updates.append(message)
                except socket.timeout: pass
                self.connection.sendall(frame({'context':'vessels.test','updates':[{'timestamp':stamp(),
                    'values':[{'path':'navigation.headingMagnetic','value':1}]}]}))
        except (ConnectionError, OSError): pass
        finally:
            record['active'] = False
            self.close_connection = True


def wait(predicate, description, timeout=12):
    until = time.monotonic()+timeout
    while time.monotonic()<until:
        if predicate(): return
        time.sleep(.04)
    raise AssertionError(description)


def sentence(body):
    checksum = 0
    for c in body: checksum ^= ord(c)
    return f'${body}*{checksum:02X}\r\n'.encode()


class NmeaPeer:
    def __init__(self, port):
        self.listener = socket.socket()
        self.listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.listener.bind(('127.0.0.1', port))
        self.listener.listen(); self.listener.settimeout(.1)
        self.connected = threading.Event()
        self.lines = queue.Queue()
        threading.Thread(target=self.run, daemon=True).start()
    def run(self):
        while not stop.is_set():
            try: client, _ = self.listener.accept()
            except socket.timeout: continue
            except OSError: break
            with client:
                client.settimeout(.05); self.connected.set()
                try:
                    while not stop.is_set():
                        try: client.sendall(self.lines.get_nowait())
                        except queue.Empty: pass
                        try:
                            if not client.recv(4096): break
                        except socket.timeout: pass
                except OSError: pass
                finally: self.connected.clear()


server = ThreadingHTTPServer(('127.0.0.1',0), Handler)
threading.Thread(target=server.serve_forever, daemon=True).start()
pypilot_nmea = NmeaPeer(20220)
signalk_nmea = NmeaPeer(10110)
with tempfile.TemporaryDirectory(prefix='mfd-signalk-output.') as directory:
    root = Path(directory)
    settings = root/'settings.json'
    settings.write_text(json.dumps(dict(magic='3A61CF00', input_usb=True, input_pypilot=False, pypilot_addr='',
        input_signalk=True, output_signalk=True, signalk_addr='127.0.0.1', signalk_port=server.server_port,
        output_signalk_sources=['wireless'])))
    log_path = root/'run.log'
    log = log_path.open('wb')
    proc = None
    def launch():
        return subprocess.Popen([binary,'--headless','--no-sound','--no-mdns','--no-web','--trace-data',
            '--data-dir',str(root),'--run-for','120'],stdin=subprocess.PIPE,stdout=log,stderr=log)
    def command(text):
        proc.stdin.write((text+'\n').encode()); proc.stdin.flush()
    def feed(speed=10):
        proc.stdin.write(sentence(f'IIMWV,270,R,{speed},N,A')); proc.stdin.flush()
    def finish():
        if proc.poll() is None: command('quit'); proc.wait(timeout=5)
        proc.stdin.close()
    try:
        proc = launch()
        wait(lambda:len(requests)==1, 'Access request missing')
        client_id = requests[0]['clientId']
        wait(lambda:any(c['active'] for c in connections), 'Anonymous input disconnected while awaiting approval')
        assert json.loads(settings.read_text())['output_signalk_sources'] == ['wireless']
        command('set output_signalk_sources wireless usb_device'); time.sleep(.2)
        feed()
        time.sleep(5.3) # This pending reading must expire, not replay after approval.
        assert len(requests)==1 and not updates
        assert ' SK ' in log_path.read_text(), 'Signal K input was blocked by approval'
        assert not (root/'signalk-token').exists()
        phase = 'approved'
        wait(lambda:(root/'signalk-token').exists(), 'Approved token was not saved')
        wait(lambda:any(c['active'] and c['authorized'] for c in connections), 'Authorized WebSocket missing')
        assert (root/'signalk-token').read_text() == valid_token
        assert (root/'signalk-token').stat().st_mode & 0o777 == 0o600
        assert 'signalk_token' not in json.loads(settings.read_text())
        time.sleep(.3)
        assert not updates, 'Old pre-approval sample was replayed'
        command('set output_signalk_sources wireless'); time.sleep(.3)
        feed(); time.sleep(.4)
        assert not updates, 'Signal K Output alone relayed serial input'
        command('set output_signalk_sources wireless usb_device'); time.sleep(.3)
        feed()
        wait(lambda:bool(updates), 'Serial NMEA was not published')
        entries = {v['path']:v['value'] for v in updates[-1]['updates'][0]['values']}
        assert abs(entries['environment.wind.speedApparent'] - 5.14444444)<.0001
        assert abs(entries['environment.wind.angleApparent'] + math.pi/2)<.0001
        assert updates[-1]['context']=='vessels.self'
        assert updates[-1]['updates'][0]['$source']=='pypilot_mfd'
        def converted(body, expected):
            count = len(updates)
            proc.stdin.write(sentence(body)); proc.stdin.flush()
            wait(lambda:len(updates)>count, 'Missing converted sentence: '+body)
            entries = {v['path']:v['value'] for d in updates[count:] for u in d['updates'] for v in u['values']}
            for path, value in expected.items():
                assert abs(entries[path]-value)<.0001, (path, entries)
        converted('IIMWV,90,T,5,M,A', {'environment.wind.speedTrue':5, 'environment.wind.angleTrue':math.pi/2})
        converted('IIROT,60,A', {'navigation.rateOfTurn':math.pi/180})
        count = len(updates)
        for body in ('IIMWV,90,R,20,N,V', 'GPRMC,120000,V,4807.038,N,01131.000,E,0,0,151126', 'GPRMC,120000,A'):
            proc.stdin.write(sentence(body))
        proc.stdin.flush(); time.sleep(.4)
        assert len(updates)==count, 'Invalid NMEA sample published'
        print('PASS pending approval keeps input live; stable readwrite request, token file, authorized delta and SI conversion',flush=True)
        count = len(updates)
        command('set output_signalk_sources wireless'); time.sleep(.3); feed(20); time.sleep(.4)
        assert len(updates)==count, 'Forwarding switch ignored'
        command('set output_signalk_sources wireless usb_device'); command('set output_signalk false')
        time.sleep(.3); feed(20); time.sleep(.4)
        assert len(updates)==count, 'Output switch ignored or network data echoed'
        command('set input_signalk false')
        wait(lambda:not any(c['active'] for c in connections), 'Both disabled did not disconnect')
        command('set output_signalk true')
        wait(lambda:any(c['active'] and c['authorized'] for c in connections), 'Output-only connection failed')
        feed(20)
        wait(lambda:len(updates)>count, 'Output-only forwarding failed')
        latest = next(c for c in reversed(connections) if c['active'])
        assert not any('subscribe' in m for m in latest['messages']), 'Output-only subscribed to input'
        assert len(requests)==1
        finish(); proc=launch()
        wait(lambda:any(c['active'] and c['authorized'] for c in connections), 'Token reuse failed on restart')
        feed(30); time.sleep(.5)
        assert len(requests)==1 and json.loads(settings.read_text())['signalk_client_id']==client_id
        print('PASS forwarding/output toggles, no network echo, output-only mode, disconnect and token reuse after restart',flush=True)

        command('set output_signalk_sources wireless usb_device usb_host'); time.sleep(.3)
        command('set pypilot_addr 127.0.0.1'); command('set input_nmea_pypilot true')
        wait(pypilot_nmea.connected.is_set, 'pypilot NMEA input did not connect')
        time.sleep(.3)
        count = len(updates)
        pypilot_nmea.lines.put(sentence('APHDM,50,M')); time.sleep(.4)
        assert len(updates)==count, 'Network NMEA input was relayed to Signal K'
        command('set input_nmea_pypilot false')
        wait(lambda:not pypilot_nmea.connected.is_set(), 'Disabled pypilot NMEA remained connected')
        command('set input_nmea_signalk true'); command('set input_signalk true')
        wait(signalk_nmea.connected.is_set, 'Signal K NMEA input did not connect')
        time.sleep(.4)
        count = len(updates)
        signalk_nmea.lines.put(sentence('IIHDM,90,M')); time.sleep(.5)
        assert len(updates)==count, 'Signal K native or NMEA input echoed to Signal K output'
        command('set input_nmea_signalk false')
        # Selecting only USB host must not accept Linux stdin (USB data).
        command('set output_signalk_sources usb_host'); time.sleep(.3)
        feed(); time.sleep(.4)
        assert len(updates)==count, 'USB host selection also enabled USB data'
        print('PASS source selections distinguish USB data/host and exclude all network inputs',flush=True)

        valid_token='replacement-token'; phase='denied'; closed_generation+=1
        wait(lambda:len(requests)==2, 'Revoked token did not trigger a new request', timeout=18)
        wait(lambda:('/signalk/v1/requests/2','denied') in access_checks and not json.loads(settings.read_text())['signalk_access_url'], 'Denied response did not complete',timeout=12)
        time.sleep(5.3)
        assert len(requests)==2, 'Denied request was repeatedly resubmitted'
        phase='pending'
        command('set output_signalk false'); time.sleep(.2); command('set output_signalk true')
        wait(lambda:len(requests)==3, 'Output toggle did not allow retry after denial')
        assert all(r['clientId']==client_id for r in requests)
        print('PASS revoked token requests approval again; denial stops retries until Output is toggled',flush=True)
        finish()
    except Exception:
        print(log_path.read_text()[-6000:])
        raise
    finally:
        if proc and proc.poll() is None: proc.kill(); proc.wait(); proc.stdin.close()
        log.close(); stop.set(); server.shutdown(); server.server_close()
        pypilot_nmea.listener.close(); signalk_nmea.listener.close()
