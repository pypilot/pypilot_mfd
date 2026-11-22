# Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.
"""Check hybrid font storage against Pillow and independent polygon coverage."""
import argparse
import importlib.util
import math
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import numpy as np
from PIL import Image, ImageDraw, ImageFont
from fontTools.ttLib import TTFont
from fontTools.pens.basePen import BasePen
from shapely.geometry import LineString, Polygon, box
from shapely.ops import polygonize, unary_union
from shapely.affinity import affine_transform
import shapely

here=Path(__file__).resolve().parent
parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument('--binary',type=Path,default=here/'testfonts')
parser.add_argument('--raster-only',action='store_true')
args=parser.parse_args()
sys.dont_write_bytecode=True
spec=importlib.util.spec_from_file_location('generate_font',here/'../generate_font.py')
generator=importlib.util.module_from_spec(spec);spec.loader.exec_module(generator)
ttf=here/'../font.ttf'

def decode_rle(data):
    output=bytearray();i=0
    while i<len(data):
        value=data[i];i+=1
        if value&128:count=(data[i]+1)*16+((value&120)>>3);i+=1
        else:count=(value>>3)+1
        output.extend(bytes([value&7])*count)
    return bytes(output)
for shade in range(8):
    for length in list(range(1,34))+list(range(4080,4129))+list(range(8190,8225)):
        source=bytes([shade])*length
        assert decode_rle(generator.rle_encode(source))==source,(shade,length)

with tempfile.TemporaryDirectory(prefix='mfd-fonts-') as temporary:
    dump=Path(temporary)/'glyphs.bin'
    subprocess.run([str(args.binary.resolve()),'--dump',str(dump)],check=True)
    raw=dump.read_bytes()
assert raw[:4]==b'FNT1'
font_count,cutoff=struct.unpack_from('<HH',raw,4);position=8;glyphs={}
while position<len(raw):
    size,code,width,height=struct.unpack_from('<HHHH',raw,position);position+=8
    pixels=np.frombuffer(raw[position:position+width*height],dtype=np.uint8).reshape(height,width).copy();position+=width*height
    glyphs[(size,code)]=pixels
assert position==len(raw)
assert len({size for size,code in glyphs})==font_count
raster_count=0
for (size,code),pixels in glyphs.items():
    font=ImageFont.truetype(str(ttf),size)
    left,top,w,h=font.getbbox(chr(code))
    assert pixels.shape==(h,w),('metrics',size,code)
    if size<=cutoff:
        # Render independently of the converter's RGBA/serialization path.
        mask=Image.new('L',(w,h));ImageDraw.Draw(mask).text((0,0),chr(code),font=font,fill=255)
        expected=np.asarray(mask,dtype=np.uint8)>>5
        if h<11:expected=np.where(expected>2,7,0).astype(np.uint8)
        assert np.array_equal(pixels,expected),('raster pixels',size,code)
        raster_count+=1
print(f'PASS: {raster_count} raster glyphs are pixel-exact, all discrete-size metrics match Pillow, RLE chunk boundaries',flush=True)
if args.raster_only:raise SystemExit(0)

font=TTFont(ttf);cmap=font.getBestCmap();glyphset=font.getGlyphSet();units=font['head'].unitsPerEm
class ReferencePen(BasePen):
    def __init__(self,tolerance):
        super().__init__(glyphset);self.contours=[];self.current=[];self.tolerance=tolerance
    def _moveTo(self,p):self.current=[p]
    def _lineTo(self,p):self.current.append(p)
    def _qCurveToOne(self,control,end):
        start=self._getCurrentPoint()
        # Uniform parametric evaluation is independent of the C++ recursive
        # subdivision. Bound each reference chord to 1/256 pixel.
        bend=math.hypot(start[0]-2*control[0]+end[0],start[1]-2*control[1]+end[1])
        steps=max(1,math.ceil(math.sqrt(bend/(4*self.tolerance))))
        for i in range(1,steps+1):
            t=i/steps;u=1-t
            self.current.append((u*u*start[0]+2*u*t*control[0]+t*t*end[0],u*u*start[1]+2*u*t*control[1]+t*t*end[1]))
    def _closePath(self):
        if self.current[-1]==self.current[0]:self.current.pop()
        self.contours.append(self.current);self.current=[]
    def _endPath(self):self._closePath()
def winding(contours,x,y):
    number=0
    for row in contours:
        for a,b in zip(row,row[1:]+row[:1]):
            cross=(b[0]-a[0])*(y-a[1])-(x-a[0])*(b[1]-a[1])
            if a[1]<=y<b[1] and cross>0:number+=1
            elif b[1]<=y<a[1] and cross<0:number-=1
    return number
def reference(size,code,w,h):
    pen=ReferencePen(units/size/256);glyphset[cmap[code]].draw(pen)
    lines=[LineString(row+[row[0]]) for row in pen.contours if len(row)>=3]
    faces=list(polygonize(unary_union(lines)))
    shape=unary_union([face for face in faces if winding(pen.contours,*face.representative_point().coords[0])])
    scale=size/units;baseline=ImageFont.truetype(str(ttf),size).getmetrics()[0]
    shape=affine_transform(shape,[scale,0,0,-scale,0,baseline])
    yy,xx=np.mgrid[:h,:w]
    if hasattr(shapely,'intersection'):
        coverage=shapely.area(shapely.intersection(shape,shapely.box(xx,yy,xx+1,yy+1)))
    else:
        coverage=np.array([shape.intersection(box(x,y,x+1,y+1)).area for y in range(h) for x in range(w)]).reshape(h,w)
    expected=np.clip(np.floor((255*coverage+.50000001)/32),0,7).astype(np.uint8)
    if h<11:expected=np.where(expected>2,7,0).astype(np.uint8)
    return expected

total_error=pixels_checked=cases=0;maximum=0
for size in (12,14,42,134):
    if size<=cutoff or (size,ord('H')) not in glyphs:continue
    for char in 'HWO8Bg@i%':
        actual=glyphs[(size,ord(char))];h,w=actual.shape
        expected=reference(size,ord(char),w,h)
        error=np.abs(actual.astype(np.int16)-expected)
        maximum=max(maximum,int(error.max()));total_error+=int(error.sum());pixels_checked+=w*h;cases+=1
        assert error.max()<=1,(size,char,'coverage error',int(error.max()))
        assert float(error.mean())<.1,(size,char,'mean coverage error',float(error.mean()))
print(f'PASS: {cases} vector glyphs against independent area coverage, holes/winding, max error {maximum}/7, mean {total_error/pixels_checked:.6f}/7',flush=True)
