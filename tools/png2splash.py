#!/usr/bin/env python3
# Copyright (C) 2026 Neil Rackett
# SPDX-License-Identifier: GPL-3.0-or-later

"""png2splash.py IN.png OUT.c

The splash TTQuake shows as it starts (vid_tt.c), from a picture 320
pixels wide with at most 16 colours, to C: its colours and its pixels,
a byte each, run-length encoded as (count, colour) pairs, counts 1 to
255. The canvas is 320 pixels wide too, so a run can go on into the next
row. Colour 0 is the commonest, the background.

The picture is the same as atarist-reminiscence's (its
tools/png2splash.py makes the ST's planes from it). It needs Pillow; the
build doesn't run this, so run it again after changing the picture, and
commit both.
"""
import sys
from collections import Counter

try:
    from PIL import Image
except ImportError:
    sys.exit("png2splash.py needs Pillow: pip install pillow")

WIDTH = 320

if len(sys.argv) != 3:
    sys.exit(__doc__)
src, out = sys.argv[1], sys.argv[2]
im = Image.open(src).convert("RGB")
w, h = im.size
if w != WIDTH or h > 240:
    sys.exit("%s is %dx%d, not %d wide and at most 240 tall"
             % (src, w, h, WIDTH))
counts = Counter(im.getdata())
if len(counts) > 16:
    sys.exit("%s has %d colours, more than 16" % (src, len(counts)))
colours = [c for c, _ in counts.most_common()]
index = {c: i for i, c in enumerate(colours)}

pixels = [index[c] for c in im.getdata()]
rle = bytearray()
i = 0
while i < len(pixels):
    n = 1
    while i + n < len(pixels) and pixels[i + n] == pixels[i] and n < 255:
        n += 1
    rle += bytes([n, pixels[i]])
    i += n

with open(out, "w") as f:
    f.write("/*\n * Copyright (C) 2026 Neil Rackett\n"
            " * SPDX-License-Identifier: GPL-3.0-or-later\n *\n"
            " * Made by tools/png2splash.py from %s: change the picture and\n"
            " * run it again. %dx%d, %d colours, %d bytes of runs.\n */\n\n"
            % (src.split("/")[-1], w, h, len(colours), len(rle)))
    f.write('#include "quakedef.h"\n#include "tt.h"\n\n')
    f.write("const int splash_w = %d, splash_h = %d;\n" % (w, h))
    f.write("const int splash_colours = %d;\n" % len(colours))
    f.write("const unsigned char splash_palette[][3] = {\n")
    for r, g, b in colours:
        f.write("\t{%d, %d, %d},\n" % (r, g, b))
    f.write("};\n\n")
    f.write("const int splash_rle_bytes = %d;\n" % len(rle))
    f.write("const unsigned char splash_rle[] = {\n")
    for j in range(0, len(rle), 16):
        f.write("\t" + ", ".join("%d" % b for b in rle[j:j + 16]) + ",\n")
    f.write("};\n")
print("%s: %dx%d, %d colours, %d bytes of runs" % (out, w, h, len(colours),
                                                   len(rle)))
