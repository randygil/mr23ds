#!/usr/bin/env python3
"""px.py <frames dir> <frame> x,y ... : colours of display pixels in a dumped frame (for RT_SCRIPT)"""
import sys
from PIL import Image
im = Image.open("%s/%05d.bmp" % (sys.argv[1], int(sys.argv[2]))).convert("RGB")
print(im.size)
for a in sys.argv[3:]:
    x, y = (int(v) for v in a.split(","))
    print(a, "%02X%02X%02X" % im.getpixel((x, y)))
