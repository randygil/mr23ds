#!/usr/bin/env python3
"""stuck.py <frames dir> <frame>...: STUCK when Pabs's portrait is still on screen in all of them"""
import os, sys
from PIL import Image, ImageChops, ImageStat

def crop(path):
    im = Image.open(path).convert("RGB")
    w, h = im.size
    return im.crop((int(w * 0.78), int(h * 0.09), int(w * 0.92), int(h * 0.33))).resize((45, 58))

ref = crop(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "build", "ref_pabs.bmp"))
d = [sum(ImageStat.Stat(ImageChops.difference(ref, crop("%s/%05d.bmp" % (sys.argv[1], int(n))))).mean) / 3 for n in sys.argv[2:]]
print("STUCK" if max(d) < 12 else "OK", " ".join("%.0f" % x for x in d))
