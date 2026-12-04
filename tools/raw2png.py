# Copyright (C) 2026 Neil Rackett
# SPDX-License-Identifier: GPL-3.0-or-later

"""raw2png.py SRC DST: writes every SHOT*.RAW that TTQUAKE's ttshot command
dumped in SRC (the TT palette's 256 words, then a TT low page: 320x480,
8 planes, 16-pixel groups of 8 plane words) as a 320x480 PNG in DST."""
import glob, os, sys
import numpy as np
from PIL import Image

src, dst = sys.argv[1], sys.argv[2]
for f in sorted(glob.glob(os.path.join(src, 'SHOT*.RAW'))):
    d = open(f, 'rb').read()
    pal = np.frombuffer(d[:512], '>u2')
    rgb = np.stack([((pal >> 8) & 15) * 17, ((pal >> 4) & 15) * 17, (pal & 15) * 17], -1).astype(np.uint8)
    w = np.frombuffer(d[512:512 + 153600], '>u2').reshape(480, 20, 8)
    bits = (w[..., None] >> (15 - np.arange(16))) & 1          # 480, 20, 8, 16
    idx = (bits * (1 << np.arange(8))[None, None, :, None]).sum(2).reshape(480, 320)
    Image.fromarray(rgb[idx]).save(os.path.join(dst, os.path.basename(f)[:-4].lower() + '.png'))
