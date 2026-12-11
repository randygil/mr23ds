#!/usr/bin/env python3
"""Finds the code modules inside DATA/MF2_DATA.IMG, extracts them and works out
where each one loads. A file can hold several pieces linked for different
addresses, so the load address is voted block by block. Writes
<out>/ovl_NNN.bin and prints the --overlay arguments for recomp.py.

   mr2_overlays.py <disc.bin> <out dir>
"""
import collections, os, struct, sys
sys.path.insert(0, os.path.dirname(__file__))
from iso import Iso

EXE_END = 0x800C7800
RESIDENT = 0x800C8F50     # modules linked right after the executable's data
BLOCK = 0x1000


def segments(data):
    """[(file offset, size, address of file offset 0)] for the code in data"""
    n = len(data) // 4
    words = struct.unpack_from("<%dI" % n, data)
    pro = [k * 4 for k, w in enumerate(words) if (w >> 16) == 0x27BD and (w & 0x8000)]
    if len(pro) < 8 or sum(1 for w in words if w == 0x03E00008) < 8:
        return []
    proset = set(pro)
    votes = []                      # per block: Counter of candidate bases
    for b in range(0, len(data), BLOCK):
        c = collections.Counter()
        for k in range(b // 4, min(n, (b + BLOCK) // 4)):
            w = words[k]
            if (w >> 26) != 3:
                continue
            t = 0x80000000 | ((w & 0x3FFFFFF) << 2)
            if not EXE_END <= t < 0x80200000:
                continue
            for p in pro:
                base = t - p
                if base == RESIDENT or (base > EXE_END and not (base & 0x1FF)):
                    c[base] += 1
        votes.append(c)
    # the bases that explain the most calls in the whole file are the candidates
    total = collections.Counter()
    for c in votes:
        total.update(c)
    good = [b for b, v in total.most_common(4) if v >= 4]
    if not good:
        return []
    # walk the blocks: the base only changes on clear evidence, since a
    # handful of calls can vote for a wrong one by coincidence
    owner = []
    cur = None
    for c in votes:
        best = max(good, key=lambda b: c[b])
        if c[best] >= 2 and (cur is None or (best != cur and c[best] >= 4 and c[best] >= 3 * c[cur])):
            cur = best
        owner.append(cur)
    first = next((o for o in owner if o is not None), None)
    owner = [o if o is not None else first for o in owner]
    raw = []
    start = 0
    for i in range(1, len(owner) + 1):
        if i == len(owner) or owner[i] != owner[start]:
            off, end = start * BLOCK, min(len(data), i * BLOCK)
            base = owner[start]
            hits = sum(1 for k in range(off // 4, end // 4)
                       if (words[k] >> 26) == 3 and ((0x80000000 | ((words[k] & 0x3FFFFFF) << 2)) - base) in proset)
            raw.append([off, end, base, hits])
            start = i
    # a piece only stands on its own if calls from it land on its own
    # prologues; otherwise it is part of a neighbour
    good_segs = [r for r in raw if r[3] >= 3]
    if not good_segs:
        return []
    for r in raw:
        if r[3] >= 3:
            continue
        nxt = [g for g in good_segs if g[0] >= r[1]]
        prv = [g for g in good_segs if g[1] <= r[0]]
        if prv:
            prv[-1][1] = max(prv[-1][1], r[1])
        elif nxt:
            nxt[0][0] = min(nxt[0][0], r[0])
    merged = []
    for g in sorted(good_segs):
        if merged and merged[-1][2] == g[2] and merged[-1][1] >= g[0]:
            merged[-1][1] = max(merged[-1][1], g[1])
        else:
            merged.append(g)
    return [(g[0], g[1] - g[0], g[2]) for g in merged]


def main():
    iso = Iso(sys.argv[1])
    out = sys.argv[2]
    os.makedirs(out, exist_ok=True)
    files = {p: (l, s) for p, l, s in iso.walk()}
    tl, ts = files["DATA/MF2_DATA.OBJ"]
    img = files["DATA/MF2_DATA.IMG"][0]
    tab = iso.read(tl, ts)
    manual = {}
    mod = os.path.join(os.path.dirname(os.path.abspath(__file__)), "mr2_modules.txt")
    if os.path.exists(mod):
        for line in open(mod):
            t = line.split("#")[0].split()
            if len(t) >= 4:
                manual.setdefault(int(t[0]), []).append((int(t[2], 16), int(t[3], 16), int(t[1], 16)))
    args = []
    for i in range(len(tab) // 8):
        sec, x = struct.unpack_from("<II", tab, i * 8)
        size, flag = x & 0xFFFFFF, x >> 24
        if (flag and i not in manual) or size < 512 or size > 0x100000:
            continue
        size = (size + 2047) & ~2047      # code can run on into the padding of the last sector
        data = iso.read(img + sec, size)
        segs = segments(data)
        # pieces measured by running the game (tools/learnmod.py) replace
        # whatever was guessed for their range
        for lo, hi, base in sorted(manual.get(i, [])):
            cut = []
            for o, n, bb in segs:
                if o < lo:
                    cut.append((o, min(o + n, lo) - o, bb))
                if o + n > hi:
                    cut.append((max(o, hi), o + n - max(o, hi), bb))
            segs = sorted(cut + [(lo, hi - lo, base)])
        if not segs:
            continue
        name = "ovl_%03d" % i
        path = "%s/%s.bin" % (out, name)
        open(path, "wb").write(data)
        for k, (off, n, base) in enumerate(segs):
            nm = name if len(segs) == 1 else "%s%c" % (name, ord("a") + k)
            print("# %s: sector %d, file offset 0x%X size 0x%X at %08X" % (nm, sec, off, n, base + off), file=sys.stderr)
            args.append("--overlay %s:0x%08X:%s:0x%X:0x%X" % (nm, base + off, path, off, n))
    print(" ".join(args))


main()
