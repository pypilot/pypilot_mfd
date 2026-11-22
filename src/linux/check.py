# Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.

import json
import os
from pathlib import Path
import pty
import re
import select
import subprocess
import tempfile
import termios
import time

binary = os.environ.get("PYPILOT_MFD", str(Path(__file__).resolve().parent / "pypilot_mfd"))

def require(condition, message):
    if not condition:
        raise AssertionError(message)

def sentence(body):
    checksum = 0
    for c in body:
        checksum ^= ord(c)
    return "$" + f"{body}*{checksum:02X}\r\n"

def run(state, *options, data=""):
    command = [binary, "--no-sound", "--no-network", "--no-web", "--run-for", ".65",
               "--data-dir", str(state), *options]
    result = subprocess.run(command, input=data, capture_output=True, text=True, timeout=8)
    require(result.returncode == 0, result.stdout + result.stderr)
    return result

def ppm(path):
    with path.open("rb") as f:
        require(f.readline() == b"P6\n", "Not a PPM image")
        dimensions = tuple(map(int, f.readline().split()))
        require(f.readline() == b"255\n", "Wrong sample depth")
        pixels = f.read()
    require(len(pixels) == dimensions[0] * dimensions[1] * 3, "Incomplete frame")
    return dimensions, pixels

with tempfile.TemporaryDirectory(prefix="pypilot-linux-check.") as directory:
    root = Path(directory)
    # No renderer is selected by default; service/console-only runs need no X server.
    run(root / "no-display", data="get wifi_channel\n")
    run(root / "headless-only", "--headless")
    subprocess.run([str(Path(__file__).resolve().parent / "../tests/testdisplaypages"),
                    "none", str(root / "no-framebuffer"), "0", "1"],
                   input="", capture_output=True, text=True, check=True, timeout=8)
    for options in [("--frames", "1"), ("--screenshot", str(root / "missing.ppm"))]:
        result = subprocess.run([binary, *options], capture_output=True, text=True, timeout=3)
        require(result.returncode != 0 and "require --rgb or --mono" in result.stderr,
                "LCD option without a selected renderer was not rejected")
    print("PASS no LCD: no framebuffer, live data/expiry, console and render-option validation")
    for profile, dimensions in [("mono", (256, 160)), ("rgb", (800, 480))]:
        for mode in ("menu", "demo"):
            shot = root / f"{profile}-{mode}.ppm"
            display_options = ["--headless", "--" + profile]
            if mode == "demo": display_options.reverse()
            result = run(root / f"{profile}-{mode}", *display_options,
                         "--" + mode, "--trace-io", "--screenshot", str(shot))
            size, pixels = ppm(shot)
            colors = set(zip(pixels[0::3], pixels[1::3], pixels[2::3]))
            require(size == dimensions and len(colors) > 1, "UI did not render")
            if profile == "mono":
                require(colors <= {(i, i, i) for i in (0, 85, 170, 255)}, "Not 2bpp grayscale")
            require(result.stderr.count("LED ") == 2, "Output transitions were lost or duplicated")
        require(ppm(root / f"{profile}-menu.ppm")[1] != ppm(root / f"{profile}-demo.ppm")[1],
                "Menu and instrument pages did not differ")
        print(f"PASS {profile}: real menu/pages, framebuffer format, output tracing")

    state = root / "console"
    result = run(state, data="get\nset\nset wifi_channel 6\r\nget wifi_channel\nget wifi_channx\bel")
    require("usage: get NAME" in result.stdout and "usage: set NAME VALUE" in result.stdout,
            "Incomplete commands were not handled")
    require(result.stdout.splitlines().count("6") == 2, "CRLF/backspace/EOF lost a command")
    require(json.loads((state / "settings.json").read_text())["wifi_channel"] == 6,
            "Setting was not saved")
    require("\n6\n" in run(state, data="get wifi_channel\n").stdout, "Setting did not survive restart")
    require(run(state, data="get wifi_channel\n" * 100).stdout.splitlines().count("6") == 100,
            "Burst input lost buffered lines")
    result = run(state, data='set output_usb_sources\nset output_usb_sources usb_host rs422_2 nmea_pypilot\nget output_usb_sources\n')
    require("Allowed sources:" in result.stdout, "Source-list console help missing")
    require(json.loads((state / "settings.json").read_text())["output_usb_sources"] ==
            ["usb_host", "rs422_2", "nmea_pypilot"], "Named console sources did not persist")
    result = run(state, data='set output_usb_sources ["wireless", "usb_host"]\n')
    require(json.loads((state / "settings.json").read_text())["output_usb_sources"] ==
            ["wireless", "usb_host"], "JSON source-list command failed")
    result = run(state, data='set output_usb_sources none\n')
    require(json.loads((state / "settings.json").read_text())["output_usb_sources"] == [], "Clearing source list failed")
    print("PASS console: commands, CRLF, backspace, EOF, bursts, readable source lists and persistence")

    blank = root / "blank.ppm"
    valid = root / "valid.ppm"
    invalid = root / "invalid.ppm"
    run(root / "blank", "--mono", "--headless", "--screenshot", str(blank))
    data = sentence("IIMWV,40,R,12.5,N,A")
    # Exercise 32-bit scanf conversions on a 64-bit host with dated GPS input.
    data += sentence("GPRMC,120000,A,3748.000,N,12224.000,W,5.5,125.0,141126,,,A")
    run(root / "nmea", "--mono", "--headless", "--screenshot", str(valid), data=data)
    result = run(root / "invalid", "--mono", "--headless", "--screenshot", str(invalid),
                 data="$IIMWV,40,R,12.5,N,A*FF\n")
    require(ppm(blank)[1] != ppm(valid)[1], "NMEA input did not reach the instrument renderer")
    require(ppm(blank)[1] == ppm(invalid)[1] and "Rejected NMEA" in result.stderr,
            "Bad-checksum input changed the display")
    print("PASS piped NMEA: real parser/rendering, dated GPS input and checksum rejection")

    unknown = sentence("GPXYZ,unknown,type")
    result = run(root / "forward", data="set output_usb_host_sources usb_device\n" + unknown)
    require(unknown.strip() not in result.stdout and "Rejected NMEA" not in result.stderr,
            "Unknown valid NMEA was rejected or echoed to its origin")
    print("PASS serial routing: unknown sentences accepted and origin excluded")

    removed = ['scan_wifi', 'cpu', 'mem', 'net', 'reboot', 'rs422', 'usb_host']
    result = run(root / "commands", data="help\n" + "\n".join(removed) + "\nquit\n")
    commands = {line.split(" -- ", 1)[0] for line in result.stdout.splitlines() if " -- " in line}
    require(not commands.intersection(removed) and 'quit' in commands, "Linux command list includes hardware-only commands")
    require(result.stdout.count("command not found, try 'help'") == len(removed),
            "A removed Linux command still executes")
    print("PASS Linux command list: hardware-only commands removed; quit retained")

    # Keep stdin open with half a line; rendering and the exit timer must continue.
    with subprocess.Popen([binary, "--rgb", "--headless", "--no-sound", "--no-network", "--no-web", "--run-for", ".35",
            "--data-dir", str(root / "partial"), "--screenshot", str(root / "partial.ppm")],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE) as process:
        process.stdin.write(b"get wifi_")
        process.stdin.flush()
        process.wait(timeout=3)
        require(process.returncode == 0 and (root / "partial.ppm").exists(),
                "Partial input blocked the application loop")
    print("PASS partial pipe input leaves the application responsive")

    master, slave = pty.openpty()
    original = termios.tcgetattr(slave)
    transcript = bytearray()
    with subprocess.Popen([binary, "--no-sound", "--no-network", "--no-web",
            "--demo", "--trace-data", "--run-for", "8",
            "--data-dir", str(root / "tty")], stdin=slave, stdout=slave,
            stderr=slave) as process:
        def wait_for(condition):
            limit = time.monotonic() + 4
            while not condition():
                require(time.monotonic() < limit, "Terminal timeout: " + repr(bytes(transcript)))
                if select.select([master], [], [], .1)[0]:
                    transcript.extend(os.read(master, 8192))
        def output_lines():
            text = re.sub(rb"\x1b\[[0-9;]*[A-Za-z]", b"", bytes(transcript))
            return text.replace(b"\r", b"").splitlines()
        wait_for(lambda: b"> " in transcript)
        os.write(master, b"get wifi_ch")
        wait_for(lambda: b"> get wifi_ch" in transcript)
        marker = len(transcript)
        wait_for(lambda: b"DATA " in transcript[marker:] and b"\n" in transcript[marker:])
        diagnostics = re.findall(rb"DATA [^\n]*\n", bytes(transcript[marker:]))
        require(diagnostics and all(line.endswith(b"\r\n") for line in diagnostics),
                "Asynchronous diagnostics did not return to column zero: " + repr(diagnostics))
        flags = termios.tcgetattr(slave)[1]
        require(flags & termios.OPOST and flags & termios.ONLCR,
                "Raw editing disabled terminal newline conversion")
        os.write(master, b"\x15") # Discard partial input, then test editing normally.
        os.write(master, b"set wifi_channel 6\rget wifi_chan\t\r")
        # Wait for the next prompt/raw mode before sending more terminal input.
        # A result can arrive while linenoise is briefly restoring cooked mode.
        wait_for(lambda: output_lines().count(b"6") >= 1 and transcript.endswith(b"> "))
        os.write(master, b"\x1b[") # Split arrow-key sequence across application frames.
        time.sleep(.08)
        os.write(master, b"A\r")
        wait_for(lambda: output_lines().count(b"6") >= 2 and transcript.endswith(b"> "))
        os.write(master, b"dashboard\rdashboard A disable\rdashboard A\rdashboard_layout\rget cur_page\r")
        wait_for(lambda: b"0" in output_lines() and transcript.endswith(b"> "))
        require(b"A Wind gauges with stats" in output_lines() and b"Z Sailing" in output_lines(),
                "Dashboard listing lost its letter/descriptions in the terminal")
        require(b"command not found, try 'help'" in output_lines(),
                "The interactive geometry dump was not removed")
        os.write(master, b"\x03")
        process.wait(timeout=3)
        require(process.returncode == 0, repr(bytes(transcript)))
    require(termios.tcgetattr(slave) == original, "Terminal attributes were not restored")
    os.close(master)
    os.close(slave)
    print("PASS terminal: asynchronous CRLF output, completion, history, dashboard commands, split keys, Ctrl-C and restoration")

print("All Linux integration checks passed.")
