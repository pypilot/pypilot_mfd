# Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.


"""Local HTTP/WebSocket + NMEA + pypilot peers; no boat/network required."""
import base64
import contextlib
import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import itertools
import json
import os
from pathlib import Path
import socket
import struct
import subprocess
import tempfile
import threading
import time
from datetime import datetime, timezone

binary = os.environ.get("PYPILOT_MFD", str(Path(__file__).resolve().parent / "pypilot_mfd"))
stop = threading.Event()
pypilot_active = threading.Event()
signalk_active = threading.Event()
pypilot_active.set()
signalk_active.set()
connections = [0, 0, 0]
disconnect_next = threading.Event()

def timestamp():
    return datetime.now(timezone.utc).isoformat().replace("+00:00", "Z")

def sentence(body):
    checksum = 0
    for c in body: checksum ^= ord(c)
    return f"${body}*{checksum:02X}\r\n".encode()

def frame(data, opcode=1, final=True):
    data = data.encode() if isinstance(data, str) else data
    head = bytes([(128 if final else 0) | opcode])
    return head + (bytes([len(data)]) if len(data) < 126 else b'\x7e' + struct.pack('!H', len(data))) + data

class Handler(BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'
    def log_message(self, *args): pass
    def do_GET(self):
        if self.path == '/signalk':
            body = json.dumps({'endpoints': {'v1': {'signalk-ws': f'ws://127.0.0.1:{self.server.server_port}/stream'}}}).encode()
            self.send_response(200)
            self.send_header('Content-Length', str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        assert self.path == '/stream?subscribe=none'
        accept = base64.b64encode(hashlib.sha1((self.headers['Sec-WebSocket-Key'] + '258EAFA5-E914-47DA-95CA-C5AB0DC85B11').encode()).digest()).decode()
        self.send_response(101)
        self.send_header('Upgrade', 'websocket')
        self.send_header('Connection', 'Upgrade')
        self.send_header('Sec-WebSocket-Accept', accept)
        self.end_headers()
        connections[2] += 1
        try:
            self.connection.sendall(frame(json.dumps({'self': 'vessels.test', 'timestamp': timestamp()})))
            self.connection.setblocking(False)
            iteration = 0
            while not stop.wait(.1):
                # Drain subscriptions/pong replies; do not send commands to the app.
                try:
                    if not self.connection.recv(16384): break
                except BlockingIOError: pass
                if not signalk_active.is_set(): continue
                message = json.dumps({'context': 'vessels.test', 'updates': [{'timestamp': timestamp(), 'values': [
                    {'path': 'navigation.headingMagnetic', 'value': 300 * 3.141592653589793 / 180},
                    {'path': 'navigation.position', 'value': {'latitude': 0, 'longitude': 0}},
                    {'path': 'navigation.speedOverGround', 'value': 1 + .5 * (int(time.monotonic()) % 3)}]}]})
                # Fragment text around a ping control frame. JSON strings contain
                # braces too: the receiver must obey WS framing, not count braces.
                cut = len(message)//2
                self.connection.sendall(frame(message[:cut], final=False) + frame(b'ping', opcode=9) + frame(message[cut:], opcode=0))
                iteration += 1
                if iteration == 4 and disconnect_next.is_set():
                    disconnect_next.clear()
                    break
        except (BrokenPipeError, ConnectionResetError, OSError): pass
        self.close_connection = True

def tcp_listener(port=0):
    s = socket.socket()
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(('127.0.0.1', port))
    s.listen()
    s.settimeout(.2)
    return s

def tcp_peer(server, pypilot=False):
    def serve(peer):
        with peer:
            peer.setblocking(False)
            connections[int(pypilot)] += 1
            while not stop.wait(.1):
                try:
                    try:
                        if not peer.recv(16384): break
                    except BlockingIOError: pass
                    if not pypilot or pypilot_active.is_set():
                        peer.sendall(b'imu.heading_lowpass=200\n' if pypilot else sentence('APHDM,100.0,M'))
                except (BrokenPipeError, ConnectionResetError, OSError): break
    while not stop.is_set():
        try: peer, _ = server.accept()
        except socket.timeout: continue
        except OSError: break
        threading.Thread(target=serve, args=(peer,), daemon=True).start()

def events(path):
    result = []
    for line in path.read_text().splitlines():
        fields = line.split()
        if len(fields) == 5 and fields[0] == 'DATA' and fields[2] == '16':
            result.append((int(fields[1])/1e6, fields[3], float(fields[4])))
    return result

def selected(log, start, end, source, value):
    rows = [(s,v) for t,s,v in events(log) if start < t < end]
    assert rows, (log, 'no samples', start, end)
    assert all(s == source and abs(v-value) < .01 for s,v in rows), (log, start, end, rows)

with tempfile.TemporaryDirectory(prefix='mfd-signalk-check.') as directory, contextlib.ExitStack() as stack:
    root = Path(directory)
    nmea = stack.enter_context(tcp_listener())
    pypilot = stack.enter_context(tcp_listener(23322))
    server = ThreadingHTTPServer(('127.0.0.1', 0), Handler)
    for target, args in ((tcp_peer,(nmea,)),(tcp_peer,(pypilot,True)),(server.serve_forever,())):
        threading.Thread(target=target,args=args,daemon=True).start()
    def launch(name, n, p, s, duration, profile="mono", plot=False):
        state = root/name
        state.mkdir()
        settings = dict(magic='3A61CF00',input_usb=True,input_pypilot=bool(p),input_signalk=bool(s),
            input_nmea_tcp_client=bool(n),nmea_tcp_client_addr='127.0.0.1',nmea_tcp_client_port=nmea.getsockname()[1],
            pypilot_addr='127.0.0.1',signalk_addr='127.0.0.1',signalk_port=server.server_port)
        if plot: settings.update(enabled_dashboard_pages='K',cur_page=10)
        (state/'settings.json').write_text(json.dumps(settings))
        log = state/'run.log'
        with log.open('w') as output:
            process = subprocess.Popen([binary,'--no-sound','--no-mdns','--no-web','--headless','--'+profile,
                '--data-dir',str(state),'--trace-data','--run-for',str(duration),'--screenshot',str(state/'screen.ppm')],stdin=subprocess.PIPE,stdout=output,stderr=output)
        return process, log
    try:
        for n,p,s in itertools.product((0,1),repeat=3):
            name = f'{n}{p}{s}'
            process, log = launch(name,n,p,s,2)
            process.wait(timeout=8)
            assert process.returncode == 0, log.read_text()
            if n or p or s:
                source,value = ('PY',200) if p else ('SK',300) if s else ('NMEA',100)
                selected(log,.8,2,source,value)
            else: assert not events(log)
            process.stdin.close()
            print('network priority',name,'passed',flush=True)
        disconnect_next.set()
        before = connections[2]
        process, log = launch('reconnect-plot',0,0,1,12,profile='rgb',plot=True)
        try:
            process.wait(timeout=18)
            assert process.returncode == 0, log.read_text()
            assert connections[2] >= before + 2, 'WebSocket did not reconnect'
            selected(log,8,12,'SK',300)
            with (log.parent/'screen.ppm').open('rb') as f:
                assert f.readline() == b'P6\n'
                width,height = map(int,f.readline().split())
                assert f.readline() == b'255\n'
                pixels = f.read()
            # Only the history curve uses orange in the right-hand plot. This
            # catches samples stored on the uptime clock but drawn against UTC.
            palette=json.loads((Path(__file__).resolve().parent/'../data/color-schemes.json').read_text())
            code=palette['schemes']['dark']['colors']['gauge_text']
            rg=(0,73,182,255)  # RGB222 -> RGB332 -> screenshot RGB888
            trace=(rg[code>>4],rg[(code>>2)&3],(code&3)*85)
            orange = sum(1 for y in range(60,height-80) for x in range(width//2+50,width)
                if tuple(pixels[3*(y*width+x):3*(y*width+x)+3]) == trace)
            assert orange > 5, ('history curve missing',orange)
            print('Signal K reconnect, subscription restore and history curve passed',flush=True)
        finally:
            if process.poll() is None: process.kill(); process.wait()
            process.stdin.close()
        # Silence peers without closing them: after five seconds each stale
        # input must yield, and a returning higher-priority source must reclaim.
        process,log = launch('fallback',1,1,1,25)
        try:
            time.sleep(1.5)
            pypilot_active.clear()
            time.sleep(6)
            signalk_active.clear()
            time.sleep(6)
            signalk_active.set()
            time.sleep(1)
            pypilot_active.set()
            time.sleep(1)
            # Runtime setting changes must yield immediately, without waiting
            # for timeout. USB serial NMEA must still outrank all three feeds.
            process.stdin.write(b'set input_pypilot false\n'); process.stdin.flush()
            time.sleep(1)
            process.stdin.write(b'set input_signalk false\n'); process.stdin.flush()
            time.sleep(1)
            for _ in range(10):
                process.stdin.write(sentence('APHDM,40.0,M')); process.stdin.flush(); time.sleep(.1)
            process.stdin.write(b'quit\n');process.stdin.flush()
            process.wait(timeout=5)
            assert process.returncode == 0
            selected(log,.8,1.4,'PY',200)
            selected(log,6.8,7.3,'SK',300)
            selected(log,12.8,13.3,'NMEA',100)
            selected(log,13.8,14.3,'SK',300)
            selected(log,14.8,15.3,'PY',200)
            selected(log,15.8,16.3,'SK',300)
            selected(log,16.8,17.3,'NMEA',100)
            selected(log,17.8,18.3,'USB',40)
            assert all(connections), connections
            print('stale fallback, recovery, runtime disable and USB precedence passed',flush=True)
        finally:
            if process.poll() is None: process.kill(); process.wait()
            process.stdin.close()
    except BaseException:
        # Preserve failure evidence beyond the temporary-directory cleanup.
        import shutil
        shutil.copytree(root,'/tmp/mfd-signalk-check-failed',dirs_exist_ok=True)
        raise
    finally:
        stop.set()
        server.shutdown()
        server.server_close()
