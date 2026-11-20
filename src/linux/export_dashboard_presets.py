# Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.

"""Export A-Y constructor layouts before native fitting changes their sizes."""
import argparse
import copy
import json
from pathlib import Path
import subprocess
import tempfile

here=Path(__file__).resolve().parent
parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument('--binary',type=Path,default=here/'pypilot_mfd')
parser.add_argument('--output',type=Path,default=here/'../data/dashboard-presets.json')
parser.add_argument('--check',action='store_true',help='Compare with the saved presets instead of writing')
args=parser.parse_args()
reference=None
with tempfile.TemporaryDirectory(prefix='mfd-native-presets-') as directory:
    for mode in ['rgb','mono']:
        pages=None
        for rotation in [0,1]:
            root=Path(directory)/f'{mode}-{rotation}';root.mkdir()
            (root/'settings.json').write_text(json.dumps(dict(magic='3A61CF00',show_status=False,
                input_pypilot=False,input_signalk=False,enabled_pages='A',disabled_dashboard_pages='')))
            output=root/'native.json'
            run=subprocess.run([str(args.binary),'--no-network','--no-web','--no-sound',
                '--headless','--'+mode,'--rotation',str(rotation),'--frames','2','--data-dir',str(root),
                '--export-native-pages',str(output)],input='',capture_output=True,text=True,timeout=30)
            if run.returncode:raise RuntimeError(run.stdout+run.stderr)
            exported=json.loads(output.read_text())['pages']
            assert len(exported)==25
            if pages is None:pages=exported
            else:
                for original,other in zip(pages,exported):
                    assert original['id']==other['id']
                    for key,value in other['widgets'].items():
                        if key in original['widgets']:assert original['widgets'][key]==value,(original['id'],key)
                        original['widgets'][key]=value
                    original['layouts'].update(other['layouts'])
        for page in pages:page['layouts']['square']=copy.deepcopy(page['layouts']['landscape'])
        if reference is None:reference=pages
        else:assert reference==pages,'RGB and mono require different native definitions'
        print(f'PASS {mode}: exported 25 native pages in both orientations')
license_text=("Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>. "
    "This Program is free software; you can redistribute it and/or modify it under the terms of the "
    "GNU General Public License as published by the Free Software Foundation; either version 3 of "
    "the License, or (at your option) any later version.")
# Z (Sailing) and future JSON-only defaults have no C++ comparison constructor.
# Regenerating A-Y must retain those definitions.
native_ids={p['id'] for p in reference}
extras=[p for p in json.loads(args.output.read_text())['pages'] if p['id'] not in native_ids] if args.output.exists() else []
# Assign IDs after merging orientations: constructor traversal order can differ.
# Measurement/type/label fields remain descriptive; only layout references shrink.
for page in reference:
    ids={old:'w'+str(i) for i,old in enumerate(page['widgets'])}
    page['widgets']={ids[old]:widget for old,widget in page['widgets'].items()}
    def short_node(node):
        if isinstance(node,str): return ids[node]
        if isinstance(node,dict):
            if 'widget' in node: node['widget']=ids[node['widget']]
            if 'cells' in node: node['cells']=[short_node(child) for child in node['cells']]
        return node
    page['layouts']={aspect:short_node(grid) for aspect,grid in page['layouts'].items()}
result=dict(_copyright=license_text,version=2,pages=reference+extras)
if args.check:
    assert json.loads(args.output.read_text())==result,'Native page definitions differ; regenerate dashboard-presets.json'
else:
    args.output.write_text(json.dumps(result,indent=2,ensure_ascii=False)+'\n')
    print('Wrote',args.output)
print('Compact JSON:',len(json.dumps(result,separators=(',',':'),ensure_ascii=False).encode()),'bytes')
