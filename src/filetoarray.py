#!/usr/bin/env python3
#
#   Copyright (C) 2026 Sean D'Epagnier
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.  

import argparse
import gzip
import io
import json
import os
import re
import sys

parser = argparse.ArgumentParser(description="Embed web assets in a C++ header")
parser.add_argument("--gzip", action="store_true", help="compress source files reproducibly")
parser.add_argument("--compact-json", action="store_true", help="remove JSON whitespace before embedding")
parser.add_argument("--output", help="write a header atomically instead of stdout")
parser.add_argument("files", nargs="+")
args = parser.parse_args()
if args.output:
    sys.stdout = io.StringIO()

print("/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>\n *\n * This Program is free software; you can redistribute it and/or\n * modify it under the terms of the GNU General Public\n * License as published by the Free Software Foundation; either\n * version 3 of the License, or (at your option) any later version.\n */")


file_list = {};
for filename in args.files:
    f = open(filename, 'rb')
    data = bytearray(f.read())
    f.close();
    if args.compact_json:
        data = json.dumps(json.loads(data), ensure_ascii=False, separators=(",", ":")).encode("utf-8")
    if args.gzip:
        data = gzip.compress(data, compresslevel=9, mtime=0)

    fname = os.path.basename(filename)
    fname = fname.removesuffix(".gz")
    varname = 'asset_' + re.sub(r'[^a-zA-Z0-9_]', '_', fname)

    print('const unsigned char ' + varname + '[] = {');
    for byte in data:
        sys.stdout.write('0x%x, ' % byte);
    print('};')
    print('')
    sys.stderr.write('wrote file ' + fname + '\t\tsize: ' + str(len(data)) + ' bytes\n')
    file_list[varname] = {'path': fname, 'size': str(len(data))};

print('')
print('struct data_file {')
print('    const char *path;')
print('    int size;')
print('    const unsigned char *data;')
print('};')

print('')
print('const data_file data_files[] = {')

for varname, data in file_list.items():
    print('{"' + data['path'] + '", ' + data['size'] + ', ' + varname + '},')

print('};')

if args.output:
    temporary = args.output + ".tmp"
    try:
        with open(temporary, "w") as f:
            f.write(sys.stdout.getvalue())
        os.replace(temporary, args.output)
    finally:
        if os.path.exists(temporary):
            os.unlink(temporary)
