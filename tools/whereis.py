#!/usr/bin/env python3
"""which MF2_DATA.IMG entry holds the code at a RAM address, and where it loads:
   whereis.py <ram.bin> <disc.bin> <hex addr>..."""
import mmap, os, struct, sys
sys.path.insert(0, os.path.dirname(__file__))
from iso import Iso

ram = open(sys.argv[1], "rb").read()
iso = Iso(sys.argv[2])
files = {p: (l, s) for p, l, s in iso.walk()}
tl, ts = files["DATA/MF2_DATA.OBJ"]
img, imgsize = files["DATA/MF2_DATA.IMG"]
tab = iso.read(tl, ts)
ents = []
for i in range(len(tab) // 8):
    sec, x = struct.unpack_from("<II", tab, i * 8)
    ents.append((i, sec, x & 0xFFFFFF, x >> 24))
f = open(sys.argv[2], "rb")
mm = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
seen = set()
for arg in sys.argv[3:]:
    a = int(arg, 16) & 0x1FFFFF
    key = ram[a & ~3:(a & ~3) + 48]
    pos = mm.find(key)
    if pos < 0:
        print("%s: not found on the disc (generated or unpacked code?)" % arg)
        continue
    lba, off = pos // 2352, pos % 2352 - 24
    rel = (lba - img) * 2048 + off
    best = None
    for i, sec, size, flag in ents:
        if size and sec * 2048 <= rel < sec * 2048 + size and (best is None or size < best[2]):
            best = (i, sec, size, flag)
    if not best:
        print("%s: lba %d, outside the table" % (arg, lba))
        continue
    i, sec, size, flag = best
    base = 0x80000000 + (a & ~3) - (rel - sec * 2048)
    if (i, base) not in seen:
        seen.add((i, base))
        print("entry %d sector %d size %d flag %d loads at %08X   --overlay ovl_%03d:0x%08X" % (i, sec, size, flag, base, i, base))
