# Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.

"""A-D: original native pages, JSON native pages, and JavaScript grid parity."""
import json
import os
from pathlib import Path
import subprocess
import tempfile

here = Path(__file__).resolve().parent
binary = os.environ.get('PYPILOT_MFD', str(here/'pypilot_mfd'))
config = json.loads((here/'../data/dashboard-presets.json').read_text())
config['pages'] = [p for p in config['pages'] if p['id'] in ('display_a','display_b','display_c','display_d')]

def geometry(node):
    return {key: ([geometry(c) for c in value] if key == 'cells' else value)
            for key, value in node.items() if key in ('rect','expanding','rows','cols','cells')}

def sentence(body):
    checksum = 0
    for c in body: checksum ^= ord(c)
    return f'${body}*{checksum:02X}\n'

with tempfile.TemporaryDirectory(prefix='mfd-page-parity.') as directory:
    root = Path(directory)
    cases = []
    for display in ('rgb','mono'):
        for rotation in range(4):
            for status in (False, True):
                folder = root/f'{display}-{rotation}-{status}'
                folder.mkdir()
                (folder/'dashboard.json').write_text(json.dumps(config))
                settings = dict(magic='3A61CF00', show_status=status, enabled_pages='ABCD1234',
                                disabled_dashboard_pages='', input_usb=True, cur_page=0)
                (folder/'settings.json').write_text(json.dumps(settings))
                dump = folder/'geometry.json'
                common = [binary,'--no-network','--no-web','--no-sound',
                          '--headless','--'+display,'--rotation',str(rotation),'--data-dir',str(folder),
                          '--frames','2']
                result = subprocess.run(common+['--dump-dashboard',str(dump)],
                                        input='',capture_output=True,text=True,timeout=15)
                assert result.returncode == 0, result.stdout+result.stderr
                measured = json.loads(dump.read_text())
                for original, dashboard in zip(measured['builtins'], measured['pages']):
                    assert original == geometry(dashboard['grid']), (display,rotation,status,dashboard['id'])
                cases.append(measured)
                if status: continue  # Page identifiers in the status bar intentionally differ.
                distinct = set()
                for index, page in enumerate(config['pages']):
                    images = []
                    for dashboard in (False, True):
                        # Fresh history/settings for identical fixed NMEA input.
                        state = folder/f'{index}-{dashboard}'
                        state.mkdir()
                        settings['cur_page'] = index
                        (state/'settings.json').write_text(json.dumps(settings))
                        (state/'dashboard.json').write_text(json.dumps(config))
                        screenshot = state/'frame.ppm'
                        cmd = common+['--data-dir',str(state),'--screenshot',str(screenshot)]
                        if dashboard: cmd += ['--dashboard-page',page['id']]
                        result = subprocess.run(cmd,input=(sentence('IIMWV,40.0,R,12.3,N,A') +
                                                       sentence('IIMWV,65.0,T,8.1,N,A') +
                                                       sentence('IIMDA,29.91,I,1.0132,B,22.0,C,18.0,C')),
                                                capture_output=True,text=True,timeout=15)
                        assert result.returncode == 0, result.stdout+result.stderr
                        images.append(screenshot.read_bytes())
                    assert images[0] == images[1], (display,rotation,page['name'],'native pixels differ')
                    distinct.add(images[0])
                assert len(distinct) == 4, (display,rotation,'did not render four distinct pages')
            print(f'PASS {display} rotation {rotation}: A-D native geometry and rendered pixels',flush=True)
    comparison = root/'comparison.json'
    comparison.write_text(json.dumps(dict(config=config,cases=cases)))
    subprocess.run(['node',str(here/'check_dashboard_layout.mjs'),str(comparison)],check=True)
