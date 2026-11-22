# Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.

"""Export edited built-in pages, or the original A-Y constructor layouts."""
import argparse
import copy
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile

here=Path(__file__).resolve().parent
parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument('--binary',type=Path,default=here/'pypilot_mfd')
parser.add_argument('--output',type=Path,default=here/'../data/dashboard-presets.json')
parser.add_argument('--check',action='store_true',help='Compare with the saved presets instead of writing')
parser.add_argument('--saved',type=Path,nargs='?',const=Path.home()/'.pypilot_mfd/dashboard.json',
                    help='Promote edited built-in pages from dashboard.json (default: ~/.pypilot_mfd/dashboard.json)')
args=parser.parse_args()

def write_json(path,value):
    """Keep the source readable and replace it atomically."""
    path=path.expanduser()
    mode=path.stat().st_mode & 0o777 if path.exists() else 0o644
    temporary=None
    try:
        with tempfile.NamedTemporaryFile(mode='w',encoding='utf-8',dir=path.parent,
                                         prefix=path.name+'.',suffix='.tmp',delete=False) as file:
            temporary=Path(file.name)
            file.write(json.dumps(value,indent=2,ensure_ascii=False)+'\n')
        temporary.chmod(mode)
        os.replace(temporary,path)
    finally:
        if temporary is not None:temporary.unlink(missing_ok=True)

def builtin_page(page):
    # Same saved-page identity rules as dashboard_builtin_page() in C++.
    if page.get('id')=='sailing' and page.get('name')=='Sailing' and not page.get('builtin'):
        return 'display_z'
    if 'builtin' in page:return page['builtin']
    identity=page.get('id','')
    if re.fullmatch(r'display_[a-z]',identity):return identity
    match=re.fullmatch(r'(?:Dashboard|Display) ?([A-Z])',page.get('name',''))
    return 'display_'+match[1].lower() if match else ''

if args.saved is not None:
    saved=json.loads(args.saved.expanduser().read_text())
    result=json.loads((here/'../data/dashboard-presets.json').read_text())
    if saved.get('version')!=result['version'] or not isinstance(saved.get('pages'),list):
        parser.error('Save the layout in the current dashboard editor before exporting it')
    known={page['id'] for page in result['pages']}
    replacements={};custom=0
    for page in saved['pages']:
        if not isinstance(page,dict):parser.error('Each saved page must be an object')
        identity=builtin_page(page)
        if not identity:custom+=1;continue
        if identity not in known:parser.error(f'Unknown built-in page: {identity}')
        if identity in replacements:parser.error(f'Duplicate saved built-in page: {identity}')
        if not isinstance(page.get('widgets'),dict) or not isinstance(page.get('layouts'),dict):
            parser.error(f'Missing widgets/layouts for {identity}')
        replacements[identity]={'id':identity,**{k:v for k,v in page.items() if k not in ('id','builtin')}}
    if not replacements:parser.error('No saved built-in pages were found')
    # Preserve the catalog's A-Z order, copyright and any absent defaults.
    result['pages']=[replacements.get(page['id'],page) for page in result['pages']]
    if args.check:
        if not args.output.exists() or json.loads(args.output.read_text())!=result:
            parser.error('Saved built-in pages differ from the output presets')
        print('PASS saved built-in pages match',args.output)
    else:
        write_json(args.output,result)
        print('Wrote',args.output)
    print(f'Exported {len(replacements)} built-in pages; skipped {custom} custom pages')
    raise SystemExit(0)

reference=None
with tempfile.TemporaryDirectory(prefix='mfd-native-presets-') as directory:
    for mode in ['rgb','mono']:
        pages=None
        for aspect,rotation in [('landscape',0),('portrait',1),('square',0)]:
            root=Path(directory)/f'{mode}-{aspect}';root.mkdir()
            (root/'settings.json').write_text(json.dumps(dict(magic='3A61CF00',show_status=False,
                input_pypilot=False,input_signalk=False,enabled_pages='A',disabled_dashboard_pages='')))
            output=root/'native.json'
            command=[str(args.binary),'--no-network','--no-web','--no-sound',
                '--headless','--'+mode,'--rotation',str(rotation),'--frames','2','--data-dir',str(root),
                '--export-native-pages',str(output)]
            if aspect=='square':command+=['--square-layout']
            run=subprocess.run(command,input='',capture_output=True,text=True,timeout=30)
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
        if reference is None:reference=pages
        else:assert reference==pages,'RGB and mono require different native definitions'
        print(f'PASS {mode}: exported 25 native pages in landscape, portrait and square')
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
    def comparable(value):
        value=copy.deepcopy(value)
        def node(item):
            # Saved layouts may use "w0" or {"widget":"w0"}; both mean
            # exactly the same placement with default expansion and size.
            if isinstance(item,str):return {'widget':item}
            if isinstance(item,dict):
                if 'cells' in item:item['cells']=[node(child) for child in item['cells']]
                if item.get('fill') is False:del item['fill']
            return item
        for page in value['pages']:
            page['layouts']={aspect:node(grid) for aspect,grid in page['layouts'].items()}
        return value
    assert comparable(json.loads(args.output.read_text()))==comparable(result),'Native page definitions differ; regenerate dashboard-presets.json'
    print('PASS native page definitions match',args.output)
else:
    write_json(args.output,result)
    print('Wrote',args.output)
print('Compact JSON:',len(json.dumps(result,separators=(',',':'),ensure_ascii=False).encode()),'bytes')
