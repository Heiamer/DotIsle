"""Stitch a snapshot sequence into one labelled contact sheet.

usage: sheet.py <prefix> <count> <cols> <rows> [out]
Samples <rows*cols> frames evenly from 0..count-1.
"""
import glob
import os
import sys

from PIL import Image, ImageDraw

prefix = sys.argv[1]
count = int(sys.argv[2])
cols = int(sys.argv[3])
rows = int(sys.argv[4])
out = sys.argv[5] if len(sys.argv) > 5 else prefix + "-sheet.png"

paths = [f"{prefix}-{i:03d}.png" for i in range(count)]
paths = [p for p in paths if os.path.isfile(p)]
total = rows * cols
if len(paths) > total:
    step = (len(paths) - 1) / (total - 1)
    paths = [paths[round(i * step)] for i in range(total)]

thumbs = []
for p in paths:
    im = Image.open(p).convert("RGB")
    im.thumbnail((520, 380))
    thumbs.append((p, im))
cell_w = max(im.width for _, im in thumbs) + 12
cell_h = max(im.height for _, im in thumbs) + 26
sheet = Image.new("RGB", (cols * cell_w, rows * cell_h), (24, 24, 26))
draw = ImageDraw.Draw(sheet)
for n, (p, im) in enumerate(thumbs):
    x = (n % cols) * cell_w + 6
    y = (n // cols) * cell_h + 20
    sheet.paste(im, (x, y))
    draw.text((x, 4 + (n // cols) * cell_h), os.path.basename(p), fill=(200, 200, 200))
sheet.save(out)
print(out, sheet.size)