#!/usr/bin/env python3
"""builds RT_INPUT / autoinput.txt from button names: inp.py 400:start 700:up 760:x ...
a press lasts 6 frames; "f:x*10/60" repeats it 10 times every 60 frames; "f:x+40" holds 40 frames"""
import sys
B = dict(select=0x1, start=0x8, up=0x10, right=0x20, down=0x40, left=0x80, l2=0x100, r2=0x200, l1=0x400, r1=0x800,
         tri=0x1000, o=0x2000, x=0x4000, sq=0x8000)
ev = []
for a in sys.argv[1:]:
    f, rest = a.split(":")
    f = int(f)
    n, every, hold = 1, 60, 6
    if "*" in rest:
        rest, r = rest.split("*")
        n, every = (int(v) for v in r.split("/"))
    if "+" in rest:
        rest, h = rest.split("+")
        hold = int(h)
    m = 0
    for k in rest.split("|"):
        m |= B[k]
    for i in range(n):
        ev.append((f + i * every, m))
        ev.append((f + i * every + hold, 0))
ev.sort()
print(",".join("%d:%x" % e for e in ev))
