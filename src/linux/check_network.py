# Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.

import json
import os
from pathlib import Path
import socket
import subprocess
import tempfile
import time

binary = os.environ.get("PYPILOT_MFD", str(Path(__file__).resolve().parent / "pypilot_mfd"))

def sentence(body):
    checksum = 0
    for char in body:
        checksum ^= ord(char)
    return f"${body}*{checksum:02X}\r\n".encode()

def seed(root, name, **settings):
    state = root / name
    state.mkdir()
    values = dict(magic="3A61CF00", input_usb=True, loglevel="info", pypilot_addr="")
    values.update(settings)
    (state / "settings.json").write_text(json.dumps(values))
    return state

def image_body(path):
    with path.open("rb") as file:
        assert file.readline() == b"P6\n"
        width, height = map(int, file.readline().split())
        assert file.readline() == b"255\n"
        return file.read(width * (height - 24) * 3) # Exclude the changing status/footer.

def start(state, log, *args):
    return subprocess.Popen([binary, "--headless", "--no-sound", "--no-mdns", "--no-web",
        "--display", "mono", "--run-for", "20", "--data-dir", str(state), *args],
        stdin=subprocess.PIPE, stdout=log, stderr=log)

def finish(process):
    if process.poll() is None:
        process.stdin.write(b"quit\n")
        process.stdin.flush()
    process.wait(timeout=4)
    assert process.returncode == 0

def cleanup(process):
    if process.poll() is None:
        process.kill()
        process.wait()
    process.stdin.close()

def listener():
    server = socket.socket()
    server.bind(("127.0.0.1", 0))
    server.listen(5)
    server.settimeout(13)
    return server

with tempfile.TemporaryDirectory(prefix="pypilot-network-check.") as directory:
    root = Path(directory)
    # Reference image with networking enabled but no incoming instrument data.
    blank = root / "blank.ppm"
    baseline = seed(root, "blank")
    subprocess.run([binary, "--headless", "--no-sound", "--no-mdns", "--no-web", "--display", "mono",
        "--run-for", ".5", "--data-dir", str(baseline), "--screenshot", str(blank)],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True, timeout=5)

    with listener() as server, (root / "client.log").open("wb") as log:
        state = seed(root, "client", output_nmea_tcp_client=True, output_nmea_tcp_client_sources=['wireless', 'usb_device'])
        shot = root / "client.ppm"
        process = start(state, log, "--nmea", f"localhost:{server.getsockname()[1]}", "--screenshot", str(shot))
        try:
            peer, _ = server.accept()
            with peer:
                peer.settimeout(4)
                wind = sentence("IIMWV,40,R,12.5,N,A")
                peer.sendall(wind[:9])
                time.sleep(.15)
                peer.sendall(wind[9:])
                unknown = sentence("GPXYZ,forwarded,type")
                expected = unknown * 100
                process.stdin.write(expected)
                process.stdin.flush()
                received = b""
                while len(received) < len(expected):
                    part = peer.recv(4096)
                    assert part, "NMEA output disconnected"
                    received += part
                assert received == expected, "NMEA forwarding lost or changed sentences"
            # The client must close on EOF, reconnect, and parse new data.
            peer, _ = server.accept()
            with peer:
                peer.sendall(wind)
                time.sleep(.25)
                finish(process)
        finally:
            cleanup(process)
        output = (root / "client.log").read_text()
        assert output.count("NMEA connected to") >= 2, output
        assert image_body(shot) != image_body(blank), "TCP NMEA never reached the instrument renderer"
        print("PASS NMEA client: hostname, fragmented input, rendering, forwarding, EOF and reconnect")

    # Repeated graceful disconnects must release the five accepted-client slots.
    with listener() as reservation:
        port = reservation.getsockname()[1]
    with (root / "server.log").open("wb") as log:
        state = seed(root, "server", input_nmea_tcp_server=True, output_nmea_tcp_server=True,
                     nmea_tcp_server_port=port, output_nmea_tcp_server_sources=['wireless', 'usb_device'])
        process = start(state, log)
        try:
            for attempt in range(8):
                deadline = time.monotonic() + 4
                while True:
                    try:
                        peer = socket.create_connection(("127.0.0.1", port), timeout=.5)
                        break
                    except OSError:
                        assert time.monotonic() < deadline, "NMEA server did not listen"
                        time.sleep(.05)
                with peer:
                    peer.settimeout(2)
                    time.sleep(.12) # Allow accept() before asking for output.
                    data = sentence(f"GPXYZ,client,{attempt}")
                    process.stdin.write(data)
                    process.stdin.flush()
                    received = b""
                    while not received.endswith(b"\n"):
                        part = peer.recv(1024)
                        assert part, "NMEA server lost a client slot"
                        received += part
                    assert received == data
                time.sleep(.12)
            process.stdin.write(b"set input_nmea_tcp_server false\nset output_nmea_tcp_server false\n")
            process.stdin.flush()
            deadline = time.monotonic() + 3
            while True:
                try:
                    with socket.create_connection(("127.0.0.1", port), timeout=.2):
                        pass
                except OSError:
                    break
                assert time.monotonic() < deadline, "Disabling NMEA did not close the listener"
                time.sleep(.05)
            finish(process)
        finally:
            cleanup(process)
        print("PASS NMEA server: output, repeated disconnects release slots, disable closes listener")

    state = seed(root, "offline", input_nmea_tcp_server=True, nmea_tcp_server_port=port,
                 input_nmea_pypilot=True, pypilot_addr="127.0.0.1", enabled_pages="W", cur_page=22)
    result = subprocess.run([binary, "--headless", "--no-sound", "--no-network", "--run-for", ".6",
        "--data-dir", str(state)], capture_output=True, text=True, timeout=5)
    assert result.returncode == 0 and "connected to" not in result.stdout and "listening on" not in result.stderr
    print("PASS offline switch suppresses connections even with saved AP/network settings")

print("All Linux networking checks passed.")
