#!/usr/bin/env python3
"""Copy shared libraries into disk/LIB under the 8.3 names the kernel derives (see lib_alias in src/lsys.c).
usage: tools/mklib.py /lib/x86_64-linux-gnu/libc.so.6 ...   (symlinks are followed)"""
import os, re, shutil, sys
dst = os.path.join(os.path.dirname(__file__), '..', 'disk', 'LIB')
os.makedirs(dst, exist_ok=True)
def short(base):
    m = re.search(r'\.so(\.|$)', base)
    stem = base[:m.start()]
    name = re.sub(r'[^A-Z0-9]', '_', stem.upper())[:8]
    ver = [c for c in base[m.start() + 3:] if c.isdigit()]
    return name + '.SO' + (ver[-1] if ver else '')
for p in sys.argv[1:]:
    n = short(os.path.basename(p))
    shutil.copyfile(os.path.realpath(p), os.path.join(dst, n))
    print(p, '->', 'LIB/' + n)
