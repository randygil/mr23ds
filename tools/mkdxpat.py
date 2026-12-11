#!/usr/bin/env python3
"""dxmon.pat: the monsters of Monster Rancher 2 DX the US disc has no files for.

    mkdxpat.py <DX> <disc.bin> <out.pat>

<DX> is the folder of your own Monster Rancher 1 & 2 DX (or its MF2 data.bin, or
a folder with mf2/data/mon already taken out of it) and <disc.bin> the raw image
of your own US disc.

The game finds a monster's files by the place of its (main, sub) pair in a list
(0x800113B8: one list a breed, one after another) and a fixed slot size:
  main < 11   sector = E[263] + 623 * (place among all the pairs)
  main >= 11  sector = E[253 + main] + 655 + 4 + 87 * (place in its breed)
with E the file table at 0x80074678.  A new pair moves the ones after it, so the
patch gives the game new lists and the runtime (dxpat.c) moves what the game
then asks of the areas it touches to sectors past the end of the disc, where
the patch says what is:
  "MR2X", u32 2, u32 extents, u32 blob sectors, u32 pokes, u32 RAM bytes, u32 RAM address, u32 names, u32 areas
  extents x { u32 sector, u32 count, u32 source, u32 kind }   kind 0: the disc's sector <source>,
                                                              1: sector <source> of the blob, 2: zeros
  pokes x { u32 address, u32 old, u32 new }
  areas x { u32 first main, u32 last main, u32 sector, u32 count, u32 new sector }
  the RAM bytes (the new lists), padded to 4
  names x { u8 main, u8 sub, 13 bytes of name, 0 }
  the blob
"""
import glob
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import dxzip  # noqa: E402
from iso import Iso  # noqa: E402

IMG_LBA = 396
LISTS = 0x800113B8
ETAB = 0x80074678
RAM_AT = 0x80004000          # nothing of the game or the runtime lives here
VK = 200000                  # past the end of the disc (191871 sectors), below 99:59:74
VM = 310000
LET = ["ka", "kb", "kc", "kd", "ke", "kf", "kh", "ki", "kk", "kl", "km"] + ["m" + chr(97 + i) for i in range(26)] + ["na"]
# main, sub in the US numbering, the DX files, the name
NEW = [(5, 15, "kf_me", "ProtoMessiah"), (6, 39, "kh_xx", "Dennen"), (7, 40, "ki_xx", "New Bottle"),
       (13, 39, "mc_xx", "Tornado"), (14, 39, "md_xx", "Dangozaka"), (16, 40, "mf_xx", "Axe"),
       (18, 41, "mh_xx", "Jim Jarl")]
KPIECES = [(0, 65, ".tex"), (69, 22, "_bt.tex"), (93, 134, "_i.mmj"), (227, 74, "_a.mmj"), (301, 94, "_p.mmj"),
           (395, 36, "_v.mmj"), (431, 37, "_d.mmj"), (480, 143, "_b.mmj")]
MPIECES = [(0, 65, ".tex"), (65, 22, "_bt.tex")]
ENC = {" ": 0, ".": 63, "-": 67, "'": 84}
for i in range(10):
    ENC["0123456789"[i]] = 1 + i
for i in range(26):
    ENC[chr(65 + i)] = 11 + i
    ENC[chr(97 + i)] = 37 + i


class Dx:
    """the files under mf2/data/mon of the DX: from a folder, or from its data.bin"""

    def __init__(self, path):
        self.dir = self.zip = None
        if os.path.isdir(path):
            for d in (path, os.path.join(path, "mf2", "data", "mon"), os.path.join(path, "data", "mon")):
                if os.path.isdir(os.path.join(d, "kfhe")):
                    self.dir = d
                    return
            c = [os.path.join(r, "data.bin") for r, _, fs in os.walk(path) if "data.bin" in fs]
            c = [x for x in c if os.path.basename(os.path.dirname(os.path.dirname(os.path.dirname(x)))).upper() == "MF2"] or c
            if not c:
                raise SystemExit("no data.bin of Monster Rancher 2 DX under " + path)
            path = c[0]
        self.zip = path
        self.ent = {e["name"]: e for e in dxzip.entries(path)}
        if "mf2/data/mon/kfhe/kf_me.tex" not in self.ent:
            raise SystemExit(path + " is not the data.bin of Monster Rancher 2 DX")
        self.keys = self.password()

    def password(self):
        """the password of the zip is among the strings of the game's programs"""
        e = self.ent["mf2/data/mon/kfhe/kf_me_bt.tex"]
        if not e["flag"] & 1:
            return None
        with open(self.zip, "rb") as f:
            f.seek(e["data"])
            head = f.read(12)
        chk = (e["time"] >> 8) if e["flag"] & 8 else (e["crc"] >> 24)
        d = os.path.dirname(os.path.abspath(self.zip))
        progs = []
        for _ in range(4):
            progs += sorted(glob.glob(os.path.join(d, "*.dll")), key=lambda p: "cocos" not in p) + glob.glob(os.path.join(d, "*.exe"))
            d = os.path.dirname(d)
        for prog in progs:
            for c in dxzip.strings_of(open(prog, "rb").read()):
                k = dxzip.keys_of(c)
                if dxzip.decrypt(head, k)[11] == chk:
                    try:
                        dxzip.read(self.zip, e, k)
                    except Exception:
                        continue
                    return k
        raise SystemExit("the password of data.bin is not in the programs next to it")

    def breeds(self):
        if self.dir:
            return [d for d in os.listdir(self.dir) if os.path.isdir(os.path.join(self.dir, d))]
        return sorted({n.split("/")[3] for n in self.ent if n.startswith("mf2/data/mon/") and n.count("/") == 4})

    def read(self, breed, name):
        if self.dir:
            return open(os.path.join(self.dir, breed, name), "rb").read()
        return dxzip.read(self.zip, self.ent["mf2/data/mon/%s/%s" % (breed, name)], self.keys)


def build(dx, disc, out, say=print):
    dx = Dx(dx)
    iso = Iso(disc)
    files = {p.upper(): (l, s) for p, l, s in iso.walk()}
    exe = next((iso.read(*v) for k, v in files.items() if k.startswith("SLUS_009")), None)
    if exe is None or "DATA/MF2_DATA.OBJ" not in files:
        raise SystemExit(disc + " is not the US disc of Monster Rancher 2")
    obj_lba = files["DATA/MF2_DATA.OBJ"][0]
    obj = iso.read(*files["DATA/MF2_DATA.OBJ"])
    assert files["DATA/MF2_DATA.IMG"][0] == IMG_LBA
    text = struct.unpack_from("<I", exe, 0x18)[0]
    r32 = lambda a: struct.unpack_from("<I", exe, a - text + 0x800)[0]
    assert r32(LISTS) == 39
    ptr = [r32(LISTS + 8 + 4 * m) for m in range(39)]
    lists = []
    for m in range(38):
        b = exe[ptr[m] - text + 0x800:ptr[m + 1] - text + 0x800]
        lists.append([(b[i], b[i + 1]) for i in range(0, len(b), 2) if b[i] == m])
    E = lambda i: struct.unpack_from("<I", obj, 8 * i)[0] + obj_lba
    dirs = {d[:2]: d for d in dx.breeds() if d != "btl_con"}
    old = [list(l) for l in lists]
    for m, s, f, n in NEW:
        assert (m, s) not in lists[m]
        lists[m] = sorted(lists[m] + [(m, s)])
    newset = {(m, s): f for m, s, f, n in NEW}

    blob = bytearray()
    ext = []                  # (sector, count, source, kind)

    def real(v, n, lba):
        if ext and ext[-1][3] == 0 and ext[-1][0] + ext[-1][1] == v and ext[-1][2] + ext[-1][1] == lba:
            ext[-1] = (ext[-1][0], ext[-1][1] + n, ext[-1][2], 0)
        else:
            ext.append((v, n, lba, 0))

    def piece(v, room, breed, name, same):
        """<room> sectors at <v>: the file, from the disc where one of the slots in <same> has it"""
        d = dx.read(breed, name)
        n = (len(d) + 2047) // 2048
        if n > room:
            raise SystemExit("%s: %d sectors, the slot has %d" % (name, n, room))
        for lba in same:
            if iso.read(lba, len(d)) == d:
                real(v, room, lba)
                return 0
        ext.append((v, n, len(blob) // 2048, 1))
        blob.extend(d + bytes(n * 2048 - len(d)))
        if room > n:
            ext.append((v + n, room - n, 0, 2))
        return n

    pokes = []
    areas = []
    # the breeds with a model each
    kold = [p for m in range(11) for p in old[m]]
    knew = [p for m in range(11) for p in lists[m]]
    base = E(263)
    for j, p in enumerate(knew):
        v = VK + 623 * j
        if p in kold:
            real(v, 623, base + 623 * kold.index(p))
            continue
        f = newset[p]
        slots = [base + 623 * i for i, q in enumerate(kold) if q[0] == p[0]]
        pure = base + 623 * kold.index((p[0], p[0]))
        at = 0
        for off, room, suf in KPIECES:
            if off > at:
                real(v + at, off - at, pure + at)
            got = piece(v + off, room, dirs[f[:2]], f + suf, [s + off for s in slots])
            say("%-16s %s" % (f + suf, "%d sectors" % got if got else "on the disc"))
            at = off + room
        assert at == 623
    areas.append((0, 10, base, 623 * len(knew), VK))
    # the breeds that share one
    k = 0
    for m in range(11, 38):
        if lists[m] == old[m]:
            continue
        base = E(253 + m)
        v = VM + 5000 * k
        k += 1
        head = 659 + 87 * len(old[m])
        assert base + head <= E(254 + m) and len(lists[m]) == len(old[m]) + 1 and lists[m][-1] not in old[m]
        real(v, head, base)
        f = newset[lists[m][-1]]
        slots = [base + 659 + 87 * i for i in range(len(old[m]))]
        for off, room, suf in MPIECES:
            got = piece(v + head + off, room, dirs[f[:2]], f + suf, [s + off for s in slots])
            say("%-16s %s" % (f + suf, "%d sectors" % got if got else "on the disc"))
        areas.append((m, m, base, head + 87, v))
    ext.sort()
    for a, b in zip(ext, ext[1:]):
        assert a[0] + a[1] <= b[0]

    # the lists, one after another as the game walks them, and their pointers
    rb = bytearray()
    for m in range(38):
        pokes.append((LISTS + 8 + 4 * m, ptr[m], RAM_AT + len(rb)))
        for p in lists[m]:
            rb += bytes(p)
    rb += b"\xff\xff\xff\xff"
    rb += bytes(-len(rb) % 4)
    names = b""
    for m, s, f, n in NEW:
        e = bytes(ENC[ch] for ch in n) + b"\xff"
        assert len(e) <= 13
        names += bytes([m, s]) + e + bytes(14 - len(e))
    with open(out, "wb") as o:
        o.write(b"MR2X" + struct.pack("<8I", 2, len(ext), len(blob) // 2048, len(pokes), len(rb), RAM_AT, len(NEW), len(areas)))
        for e in ext:
            o.write(struct.pack("<4I", *e))
        for p in pokes:
            o.write(struct.pack("<3I", *p))
        for a in areas:
            o.write(struct.pack("<5I", *a))
        o.write(rb)
        o.write(names)
        o.write(blob)
    say("%d extents, %d pokes, %d sectors of files, %d bytes" % (len(ext), len(pokes), len(blob) // 2048, os.path.getsize(out)))


if __name__ == "__main__":
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    build(*sys.argv[1:4])
