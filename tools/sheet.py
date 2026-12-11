#!/usr/bin/env python3
"""contact sheet of dumped frames: sheet.py <frames dir> <out.png> [first] [step] [count]"""
import sys, os
from PIL import Image
d, out = sys.argv[1], sys.argv[2]
first = int(sys.argv[3]) if len(sys.argv) > 3 else 0
step = int(sys.argv[4]) if len(sys.argv) > 4 else 1
count = int(sys.argv[5]) if len(sys.argv) > 5 else 12
names = sorted(n for n in os.listdir(d) if n.endswith(".bmp") and int(n[:-4]) >= first)[::step][:count]
ims = [Image.open(os.path.join(d, n)).convert("RGB") for n in names]
if not ims:
    sys.exit("no frames")
w, h = 320, 240
cols = 4
rows = (len(ims) + cols - 1) // cols
sheet = Image.new("RGB", (cols * w, rows * h))
for i, im in enumerate(ims):
    sheet.paste(im.resize((w, h)), ((i % cols) * w, (i // cols) * h))
sheet.save(out)
print(names)
