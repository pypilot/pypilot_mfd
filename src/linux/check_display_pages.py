# Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.

"""Compare every original A-Y page with its editable native definition."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile

here=Path(__file__).resolve().parent
parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument('--keep',type=Path,help='Keep geometry and landscape screenshots here')
parser.add_argument('--quick',action='store_true',help='Check landscape/portrait without the status strip')
args=parser.parse_args()
config=json.loads((here/'../data/dashboard-presets.json').read_text())
assert len(config['pages'])==25
workspace=tempfile.TemporaryDirectory(prefix='mfd-all-pages-') if not args.keep else None
root=args.keep or Path(workspace.name)
root.mkdir(exist_ok=True,parents=True)
try:
    for mode in ['rgb','mono']:
        for rotation in ([0,1] if args.quick else range(4)):
            for status in ([False] if args.quick else [False,True]):
                folder=root/f'{mode}-{rotation}-{int(status)}';folder.mkdir(exist_ok=True)
                (folder/'dashboard.json').write_text(json.dumps(config))
                (folder/'settings.json').write_text(json.dumps(dict(magic='3A61CF00',input_usb=True,
                    show_status=status,cur_page=0,mirror=0,enabled_pages='ABCDEFGHIJKLMNOPQRSTUVWXY',
                    disabled_dashboard_pages='')))
                env=dict(os.environ)
                if args.keep and rotation==0 and not status:env['MFD_KEEP_IMAGES']='1'
                result=subprocess.run([str(here/'../tests/testdisplaypages'),mode,str(folder),str(rotation),str(int(status))],
                    input='',capture_output=True,text=True,timeout=120,env=env)
                (folder/'run.log').write_text(result.stdout+result.stderr)
                if result.returncode:raise AssertionError(result.stdout+result.stderr)
                print(f'PASS {mode}, rotation {rotation}, status {status}: A-Y native geometry and rendered pixels',flush=True)
    # Use the same native measurements to verify the unmodified JavaScript grid
    # passes (browser text minimum reservations are exercised separately).
    cases=[json.loads(p.read_text()) for p in root.glob('*/geometry.json')]
    (root/'comparison.json').write_text(json.dumps(dict(config=config,cases=cases)))
    subprocess.run(['node',str(here/'check_dashboard_layout.mjs'),str(root/'comparison.json')],check=True)
finally:
    if workspace:workspace.cleanup()
