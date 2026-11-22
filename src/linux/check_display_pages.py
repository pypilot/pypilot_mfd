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
parser.add_argument('--square',action='store_true',help='Also compare the representative square aspect')
parser.add_argument('--baseline',type=Path,help='Compare drawing sizes and unchanged-size widget pixels with an earlier --keep run')
args=parser.parse_args()
config=json.loads((here/'../data/dashboard-presets.json').read_text())
assert len(config['pages'])==26
workspace=tempfile.TemporaryDirectory(prefix='mfd-all-pages-') if not args.keep else None
root=args.keep or Path(workspace.name)
root.mkdir(exist_ok=True,parents=True)
size_checks=pixel_checks=0
square_types={'wind','gauge','heel','route','gps_wind'}
def compare_baseline(folder, mode, rotation, status):
    global size_checks,pixel_checks
    from PIL import Image
    previous=args.baseline/folder.name
    old=json.loads((previous/'geometry.json').read_text())
    new=json.loads((folder/'geometry.json').read_text())
    assert (old['width'],old['height'])==(new['width'],new['height'])
    for index,(a,b) in enumerate(zip(old['pages'],new['pages'])):
        assert a['id']==b['id']
        definition=next(p for p in config['pages'] if p['id']==a['id'])
        def compare(a,b,path=()):
            global size_checks,pixel_checks
            if a is None:
                assert b is None
                return
            if 'cells' in a:
                assert len(a['cells'])==len(b['cells'])
                for i,(ac,bc) in enumerate(zip(a['cells'],b['cells'])):compare(ac,bc,path+(i,))
                return
            assert a['widget']==b['widget']
            ax,ay,aw,ah=a['rect'];bx,by,bw,bh=b['rect']
            square=definition['widgets'][a['widget']]['type'] in square_types
            draw_w=draw_h=min(bw,bh) if square else 0
            if not square:draw_w,draw_h=bw,bh
            identity=(mode,rotation,status,definition['id'],a['widget'])
            assert draw_w>=aw and draw_h>=ah,(*identity,'shrank',(aw,ah),(draw_w,draw_h))
            size_checks+=1
            if (aw,ah)==(draw_w,draw_h) and aw>0 and ah>0:
                # Render each widget on a cleared framebuffer: whole-page crops
                # can include a neighboring circle edge or overflowing glyph.
                filename=f'widget-{chr(65+index)}'+''.join('-'+str(i) for i in path)+'.ppm'
                before=Image.open(previous/filename).convert('RGB')
                after=Image.open(folder/filename).convert('RGB')
                if square:
                    x=(bw-draw_w)//2;y=(bh-draw_h)//2
                    after=after.crop((x,y,x+draw_w,y+draw_h))
                    bx+=x;by+=y
                assert before.size==after.size and before.tobytes()==after.tobytes(),(*identity,'isolated drawing changed without a size change')
                pixel_checks+=1
        compare(a['grid'],b['grid'])

try:
    for mode in ['rgb','mono']:
        cases=[(rotation,False) for rotation in ([0,1] if args.quick else range(4))]
        if args.square:cases.append((0,True))
        for rotation,square in cases:
            for status in ([False] if args.quick else [False,True]):
                label='square' if square else str(rotation)
                folder=root/f'{mode}-{label}-{int(status)}';folder.mkdir(exist_ok=True)
                (folder/'dashboard.json').write_text(json.dumps(config))
                (folder/'settings.json').write_text(json.dumps(dict(magic='3A61CF00',input_usb=True,
                    show_status=status,cur_page=0,mirror=0,enabled_pages='ABCDEFGHIJKLMNOPQRSTUVWXY',
                    disabled_dashboard_pages='')))
                env=dict(os.environ)
                if square:env['MFD_CHECK_SQUARE_LAYOUT']='1'
                else:env.pop('MFD_CHECK_SQUARE_LAYOUT',None)
                if args.keep or args.baseline:env['MFD_KEEP_WIDGET_IMAGES']='1'
                if args.keep and rotation==0 and not status:env['MFD_KEEP_IMAGES']='1'
                result=subprocess.run([str(here/'../tests/testdisplaypages'),mode,str(folder),str(rotation),str(int(status))],
                    input='',capture_output=True,text=True,timeout=120,env=env)
                (folder/'run.log').write_text(result.stdout+result.stderr)
                if result.returncode:raise AssertionError(result.stdout+result.stderr)
                if args.baseline:compare_baseline(folder,mode,rotation,status)
                print(f'PASS {mode}, {"square" if square else "rotation "+str(rotation)}, status {status}: A-Y native geometry and rendered pixels',flush=True)
    # Use the same native measurements to verify the unmodified JavaScript grid
    # passes (browser text minimum reservations are exercised separately).
    cases=[json.loads(p.read_text()) for p in root.glob('*/geometry.json')]
    (root/'comparison.json').write_text(json.dumps(dict(config=config,cases=cases)))
    subprocess.run(['node',str(here/'check_dashboard_layout.mjs'),str(root/'comparison.json')],check=True)
    if args.baseline:print(f'PASS baseline: {size_checks} widget drawing areas never shrink; {pixel_checks} same-size isolated drawings retain identical pixels at a common origin',flush=True)
finally:
    if workspace:workspace.cleanup()
