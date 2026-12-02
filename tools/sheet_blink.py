"""Tremble of thin water in a Debug.View=Height recording: how many of its pixels blink.
Water that spreads and goes turns a pixel on once and off once. A pattern boiling through it turns pixels off and on again
within a few frames. Thin water: covered but low, blue (coverage) well above red (height).
Blink: off-on-off or on-off-on across frames t, t+1, t+2, over the pixels thin at t+1 or at t.
Usage: blink.py <run dir with rec0_*.png> [--crop out.png]"""
import glob
import sys

import numpy as np
from PIL import Image


def thin(path):
    a = np.asarray(Image.open(path).convert('RGB'), dtype=np.float32)
    r, b = a[..., 0], a[..., 2]
    return (b > 40.0) & (r < 0.35 * b)


d = sys.argv[1]
fs = sorted(glob.glob(d + '/rec0_*.png'))
masks = [thin(f) for f in fs]
blink, total, area = 0, 0, 0
for a, b, c in zip(masks, masks[1:], masks[2:]):
    blink += int(((a & ~b & c) | (~a & b & ~c)).sum())
    total += int((a | b).sum())
    area += int(b.sum())
print(f'{d[-32:]:>32}  frames {len(fs)}  thin water {area / max(len(masks), 1):8.0f} px per frame  blink {100.0 * blink / max(total, 1):5.2f} %')
