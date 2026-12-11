#!/usr/bin/env python3
"""vram2png.py <vram.bin> <out.png> [x y w h] : a VRAM dump (1024x512, 15 bit) as an image"""
import sys, struct
from PIL import Image
d = open(sys.argv[1], "rb").read()
x, y, w, h = (int(v) for v in sys.argv[3:7]) if len(sys.argv) > 6 else (0, 0, 1024, 512)
im = Image.new("RGB", (w, h))
px = im.load()
for j in range(h):
    row = struct.unpack_from("<%dH" % w, d, ((y + j) * 1024 + x) * 2)
    for i, v in enumerate(row):
        px[i, j] = ((v & 31) << 3, ((v >> 5) & 31) << 3, ((v >> 10) & 31) << 3)
im.save(sys.argv[2])
