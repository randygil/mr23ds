#!/usr/bin/env python3
"""The special monsters of Monster Rancher 2 DX as entries of the Shrine's list.

    mkdxmon.py <SDATA_MONSTER.csv of DX> <RAM dump of the US game> <out.txt>

A line of the list is  Monstruo especial - <name> (<breed>)<TAB>!<80 hex><gate>
where the hex is the 40-byte record the Shrine keeps for a disc it knows (see
ui.c) and the gate is B for the ones DX gives only after meeting them (the
bosses of the expeditions and the two of the Legend Cup), '-' otherwise.

The record, from the columns of the DX table (the game's own records for the
discs it knows match them field by field):
  0 main, 1 sub, 2 life in weeks (the US game's are 100 longer than DX's),
  4 six stats Lif Pow Def Ski Spd Int, 16 their six growths, 22 23 two bytes,
  24 flags, 28 techniques, 32 nature (low byte) and its class, 36 flags.
The names are the US game's own (its table of species, 13 bytes a name).
"""
import struct
import sys

BREEDS = ["Pixie", "Dragon", "Centaur", "ColorPandora", "Beaclon", "Henger", "Wracky", "Golem", "Zuum", "Durahan",
          "Arrow Head", "Tiger", "Hopper", "Hare", "Baku", "Gali", "Kato", "Zilla", "Bajarl", "Mew", "Phoenix",
          "Ghost", "Metalner", "Suezo", "Jill", "Mocchi", "Joker", "Gaboo", "Jell", "Undine", "Niton", "Mock",
          "Ducken", "Plant", "Monol", "Ape", "Worm", "Naga"]
# met in an expedition or in the Legend Cup before the Shrine gives them (DX)
GATED = {(1, 39), (2, 40), (7, 39), (8, 39), (10, 39), (11, 39), (12, 39), (16, 39), (17, 39), (20, 39), (24, 39),
         (27, 39), (34, 41), (35, 39), (37, 39), (23, 42), (25, 40)}
LEFT_OUT = {(1, 38)}        # Moo: in no version
DX_ONLY_MIX = {(5, 15)}     # Proto Messiah: a mix the US game has no files for
# The US game put its own special at 38 of six breeds and dropped the Japanese one
# that was there; DX has both, the Japanese one at 38 and the US one last.  Here
# the US numbers stay (the saves have them): US sub -> DX sub.
REMAP = {6: {38: 39}, 7: {38: 40}, 13: {38: 39}, 14: {38: 39}, 16: {38: 40}, 18: {38: 41}}
# the ones the US disc has no files for, which dxmon.pat brings (tools/mkdxpat.py,
# the same names): US pair -> name, DX pair
ADDED = {(5, 15): ("ProtoMessiah", (5, 15)), (6, 39): ("Dennen", (6, 38)), (7, 40): ("New Bottle", (7, 38)),
         (13, 39): ("Tornado", (13, 38)), (14, 39): ("Dangozaka", (14, 38)), (16, 40): ("Axe", (16, 38)),
         (18, 41): ("Jim Jarl", (18, 38))}
CH = {0: " "}
for i in range(10):
    CH[1 + i] = "0123456789"[i]
for i in range(26):
    CH[11 + i] = chr(65 + i)
    CH[37 + i] = chr(97 + i)
CH.update({63: ".", 67: "-", 84: "'"})


def names(ram):
    """The species names of the US game, by (main, sub)."""
    key = bytes([0x1A, 0x33, 0x2D, 0x37, 0x33, 0x32, 0xFF])       # "Poison"
    at = ram.find(key)
    if at < 0:
        raise SystemExit("the species table is not in this dump")
    def name(o):
        b = ram[o:o + 13]
        e = b.find(b"\xff")
        if e <= 0 or any(x not in CH for x in b[:e]):
            return None
        return "".join(CH[x] for x in b[:e])
    while name(at - 13):
        at -= 13
    tab = []
    while name(at + 13 * len(tab)):
        tab.append(name(at + 13 * len(tab)))
    # blocks: one a breed, its mixes by sub and then its specials; the pure one
    # carries the breed's own name
    first = tab.index("Pixie")
    return tab[first:]


def main():
    rows = [l.split(",") for l in open(sys.argv[1], encoding="utf-8-sig").read().splitlines()]
    ram = open(sys.argv[2], "rb").read()
    tab = names(ram)
    subs = {}
    for c in rows:
        subs.setdefault(int(c[2]), set()).add(int(c[3]))
    pos = 0
    out = []
    for m in range(38):
        mixes = sorted(s for s in subs[m] if s < 38)
        pure = BREEDS[m]
        # where this breed's block starts and how long it is, from its own name
        try:
            p = tab.index(pure, pos)
        except ValueError:
            raise SystemExit("no name for " + pure)
        nxt = len(tab)
        if m < 37:
            nmix = sorted(s for s in subs[m + 1] if s < 38)
            q = tab.index(BREEDS[m + 1], p + 1)
            # DX has mixes the US game lacks: the pure one's place gives the start anyway
            nxt = q - sum(1 for s in nmix if s < m + 1)
            cand = [x for x in range(q - len(nmix), q + 1) if x > p]
        # the specials are the last names of the block
        specials = sorted(s for s in subs[m] if s >= 38)
        block_end = nxt
        out.append((m, p, block_end, mixes, specials))
        pos = p + 1
    lines = []
    for m, p, end, mixes, specials in out:
        before = sum(1 for s in mixes if s < m)
        start = p - before
        # the US block may be shorter than DX's list (mixes and specials only DX has)
        block = tab[start:end]
        nreg = len([x for x in mixes if (m, x) not in DX_ONLY_MIX])
        if not 0 <= len(block) - nreg <= len(specials):
            sys.stderr.write("breed %d: block of %d names, %d mixes and %d specials in DX\n" % (m, len(block), nreg, len(specials)))
            continue
        us_specials = block[nreg:]
        todo = [(38 + j, nm, (m, REMAP.get(m, {}).get(38 + j, 38 + j))) for j, nm in enumerate(us_specials)]
        todo += [(s2, v[0], v[1]) for (m2, s2), v in sorted(ADDED.items()) if m2 == m]
        for s, nm, (dm, ds) in todo:
            if (m, s) in LEFT_OUT:
                continue
            c = next((c for c in rows if int(c[2]) == dm and int(c[3]) == ds and c[27] == "1"), None)
            if c is None:
                sys.stderr.write("no DX row for %d/%d %s\n" % (m, s, nm))
                continue
            life = int(c[4])
            if life > 1:
                life += 100
            st = [int(c[k]) for k in (7, 8, 12, 10, 11, 9)]
            gr = [int(c[k]) for k in (13, 14, 18, 16, 17, 15)]
            rec = struct.pack("<BBH6H6BBBIIII", m, s, life, *st, *gr, int(c[19]), int(c[20]), int(c[21]),
                              int(c[22], 2), (int(c[5]) & 255) | (int(c[6]) << 8), int(c[25]))
            assert len(rec) == 40
            lines.append("Monstruo especial - %s (%s)\t!%s%s" % (nm, BREEDS[m], rec.hex().upper(), "B" if (m, s) in GATED else "-"))
    open(sys.argv[3], "w", encoding="latin-1", newline="\n").write("\n".join(lines) + "\n")
    print(len(lines), "monsters")
    for l in lines:
        print(l.split("\t")[0][20:], l[-1])


main()
