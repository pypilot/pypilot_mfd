# Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.

"""Capture real SDL output: lazy startup, alarm tone, idle shutdown and reopening."""
import array
import json
import os
from pathlib import Path
import subprocess
import tempfile
import time

binary = os.environ.get("PYPILOT_MFD", str(Path(__file__).resolve().parent / "pypilot_mfd"))

with tempfile.TemporaryDirectory(prefix="mfd-audio-check-") as directory:
    root = Path(directory)
    recording, log = root / "audio.raw", root / "run.log"
    (root / "settings.json").write_text(json.dumps(dict(
        magic="3A61CF00", gps_speed_alarm=True, gps_min_speed_alarm_knots=10,
        gps_max_speed_alarm_knots=20, buzzer_volume=5)))
    with log.open("w") as output:
        proc = subprocess.Popen([binary, "--demo", "--no-network", "--trace-io",
            "--run-for", "20", "--data-dir", str(root)], stdin=subprocess.PIPE,
            stdout=output, stderr=output, text=True,
            env={**os.environ, "SDL_AUDIODRIVER": "disk", "SDL_DISKAUDIOFILE": str(recording)})

    def wait_for(predicate, timeout=8):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            assert proc.poll() is None, log.read_text()
            if predicate(): return
            time.sleep(.05)
        raise AssertionError(log.read_text())

    def command(text):
        proc.stdin.write(text + "\n")
        proc.stdin.flush()

    try:
        wait_for(lambda: "menu_setup" in log.read_text())
        assert not recording.exists(), "Silent startup opened the audio device"
        wait_for(lambda: "audio enabled" in log.read_text() or "Built without SDL2" in log.read_text())
        if "Built without SDL2" in log.read_text():
            print("SKIP audio: this build has no SDL2 support")
        else:
            command("set gps_speed_alarm false")
            # The SDL disk driver needs no sound card. Its worker must disappear
            # after the beep and idle grace period, not keep writing silence.
            def audio_stopped():
                for path in Path(f"/proc/{proc.pid}/task").glob("*/comm"):
                    try:
                        if path.read_text().startswith("SDLAudio"): return False
                    except FileNotFoundError:
                        pass # A worker can exit between globbing and reading.
                return True
            wait_for(audio_stopped)
            samples = array.array("f", recording.read_bytes())
            assert len(samples) > 512 and max(map(abs, samples)) > .02
            for offset in range(0, len(samples) - 512, 128):
                segment = samples[offset:offset+512]
                if sum(abs(v) > 1e-8 for v in segment) > 400:
                    crossings = sum(a <= 0 < b for a, b in zip(segment, segment[1:]))
                    frequency = crossings * 48000 / 511
                    assert 3800 < frequency < 4200, frequency
                    break
            else:
                raise AssertionError("Missing the requested 4000 Hz alarm tone")
            size = recording.stat().st_size
            time.sleep(.3)
            assert recording.stat().st_size == size, "Idle audio still writes silence"
            command("set gps_speed_alarm true")
            wait_for(lambda: log.read_text().count("audio enabled") == 2)
            print("PASS audio: silent startup, 4000 Hz alarm, idle shutdown and later reopening")
    finally:
        if proc.poll() is None: proc.terminate()
        proc.wait(timeout=5)
