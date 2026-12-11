#!/usr/bin/env python3
"""Turns the RAM dumps of a run (code that ran outside every known module) into
entries of tools/mr2_modules.txt: the piece of an MF2_DATA.IMG file that was in
RAM, measured by comparing the file with the dump.
   learnmod.py <run dir> <disc.bin>"""
import glob, mmap, os, struct, sys
sys.path.insert(0, os.path.dirname(__file__))
from iso import Iso

BLK = 64
GAP = 0x600          # data the game has modified since loading can sit between matching blocks

run, disc = sys.argv[1], sys.argv[2]
mod = os.path.join(os.path.dirname(os.path.abspath(__file__)), "mr2_modules.txt")
known = {}
if os.path.exists(mod):
    for line in open(mod):
        t = line.split("#")[0].split()
        if len(t) >= 4:
            known[(int(t[0]), int(t[1], 16))] = (int(t[2], 16), int(t[3], 16))
iso = Iso(disc)
files = {p: (l, s) for p, l, s in iso.walk()}
tl, ts = files["DATA/MF2_DATA.OBJ"]
img = files["DATA/MF2_DATA.IMG"][0]
tab = iso.read(tl, ts)
ents = []
for i in range(len(tab) // 8):
    sec, x = struct.unpack_from("<II", tab, i * 8)
    if x & 0xFFFFFF and not x >> 24:
        ents.append((i, sec, ((x & 0xFFFFFF) + 2047) & ~2047))
f = open(disc, "rb")
mm = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)


def extent(ram, data, base, off):
    """[lo, hi) of the file that is in RAM at base, around offset off"""
    def same(o):
        a = (base + o) & 0x1FFFFF
        blk = data[o:o + BLK]
        return len(blk) == BLK and any(blk) and ram[a:a + BLK] == blk
    o0 = off & ~(BLK - 1)
    lo = hi = o0
    o, miss = o0, 0
    while o + BLK <= len(data) and miss <= GAP:
        if same(o):
            hi, miss = o + BLK, 0
        else:
            miss += BLK
        o += BLK
    o, miss = o0 - BLK, 0
    while o >= 0 and miss <= GAP:
        if same(o):
            lo, miss = o, 0
        else:
            miss += BLK
        o -= BLK
    return lo, hi


changed = 0
addrs = set()
if os.path.exists(os.path.join(run, "interp_calls.txt")):
    for line in open(os.path.join(run, "interp_calls.txt")):
        t = line.split()
        if len(t) == 2 and t[1] == "?":
            addrs.add(int(t[0], 16))
cache = {}
for path in sorted(glob.glob(os.path.join(run, "miss_*.bin"))):
    ram = open(path, "rb").read()
    for a in sorted(addrs):
        o = a & 0x1FFFFC
        key = ram[o:o + 48]
        if not any(key):
            continue
        pos = mm.find(key)
        if pos < 0 or mm.find(key, pos + 1) >= 0:
            continue            # not on the disc, or not unique
        rel = (pos // 2352 - img) * 2048 + pos % 2352 - 24
        own = [e for e in ents if e[1] * 2048 <= rel < e[1] * 2048 + e[2]]
        if not own:
            continue
        i, sec, size = min(own, key=lambda e: e[2])
        off = rel - sec * 2048
        base = 0x80000000 + o - off
        if i not in cache:
            cache[i] = iso.read(img + sec, size)
        lo, hi = extent(ram, cache[i], base, off)
        k = (i, base)
        if k in known:
            lo, hi = min(lo, known[k][0]), max(hi, known[k][1])
        if known.get(k) != (lo, hi):
            known[k] = (lo, hi)
            changed += 1
with open(mod, "w", newline="\n") as fh:
    fh.write("# pieces of MF2_DATA.IMG files as the game loads them (found with tools/learnmod.py)\n"
             "# entry  address of file offset 0  first offset  end offset\n")
    for (i, base), (lo, hi) in sorted(known.items()):
        fh.write("%d 0x%08X 0x%X 0x%X\n" % (i, base, lo, hi))
print("%d module pieces updated, %d known" % (changed, len(known)))
