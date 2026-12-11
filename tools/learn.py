#!/usr/bin/env python3
"""merges the addresses a run had to interpret into the seed list:
   learn.py <run dir>/interp_calls.txt tools/mr2_extra_seeds.txt
addresses without a known unit ("?") are listed and left out"""
import sys

src, dst = sys.argv[1], sys.argv[2]
have = set()
try:
    have = set(tuple(l.split()) for l in open(dst) if l.strip())
except FileNotFoundError:
    pass
new, unknown = 0, []
try:
    lines = open(src).read().split("\n")
except FileNotFoundError:
    lines = []
for l in lines:
    t = tuple(l.split())
    if not t:
        continue
    if len(t) < 2 or t[1] == "?":
        unknown.append(t[0])
        continue
    if t not in have:
        have.add(t)
        new += 1
with open(dst, "w", newline="\n") as fh:
    for t in sorted(have):
        fh.write(" ".join(t) + "\n")
print("%d new seeds, %d total; unknown owner: %s" % (new, len(have), " ".join(sorted(unknown)) or "none"))
