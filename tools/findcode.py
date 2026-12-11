#!/usr/bin/env python3
"""locate RAM contents on the disc: findcode.py <ram.bin> <disc.bin> <hex addr> [len]
prints the file/offset whose 2048-byte user data holds the bytes at that address"""
import sys, mmap
sys.path.insert(0, __import__("os").path.dirname(__file__))
from iso import Iso
ram = open(sys.argv[1], "rb").read()
a = int(sys.argv[3], 16) & 0x1FFFFF
n = int(sys.argv[4]) if len(sys.argv) > 4 else 64
key = ram[a:a + n]
iso = Iso(sys.argv[2])
f = open(sys.argv[2], "rb")
mm = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
files = sorted((l, s, p) for p, l, s in iso.walk())
pos = 0
while True:
    pos = mm.find(key, pos)
    if pos < 0:
        break
    lba, off = pos // 2352, pos % 2352 - 24
    owner = [(p, l) for l, s, p in files if l <= lba < l + (s + 2047) // 2048]
    if owner:
        p, l = owner[0]
        print("%s +0x%X (lba %d, sector offset %d)" % (p, (lba - l) * 2048 + off, lba, off))
    else:
        print("lba %d offset %d" % (lba, off))
    pos += 1
