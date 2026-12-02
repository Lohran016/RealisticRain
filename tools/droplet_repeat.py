"""Whether droplets come back in the same places, in a rain_lab recording of Debug.View=Droplets with wipers running (red:
droplet cover, blue 0 on the glass). Droplets at fixed places read as a printed pattern: every drop reveals the same dots.

For frames at least `gap` apart: of the droplet pixels in one frame, the share that are droplet pixels in the other, against
what chance gives for that density (the ratio is 1 when the places are unrelated). Also the share of the glass holding them.
Usage: droplet_repeat.py <run dir with rec0_*.png> [--gap frames]"""
import glob
import sys

import numpy as np
from PIL import Image


def main():
    d = sys.argv[1]
    gap = int(sys.argv[sys.argv.index('--gap') + 1]) if '--gap' in sys.argv else 4
    frames = [np.asarray(Image.open(f).convert('RGB'), dtype=np.float32) for f in sorted(glob.glob(d + '/rec0_*.png'))]
    glass = frames[0][..., 2] == 0
    masks = [glass & (a[..., 0] > 40) for a in frames]
    ratios, cover = [], []
    for i in range(len(masks)):
        cover.append(masks[i].sum() / max(glass.sum(), 1))
        for j in range(i + gap, len(masks)):
            n = masks[i].sum()
            if n < 200 or masks[j].sum() < 200:
                continue
            chance = masks[j].sum() / max(glass.sum(), 1)
            ratios.append((masks[i] & masks[j]).sum() / n / max(chance, 1e-9))
    print(f'{d[-30:]:>30}  frames {len(frames)}  droplets cover {100 * np.mean(cover):.2f} % of the glass  same places: {np.median(ratios) if ratios else 0:.1f} x chance ({len(ratios)} pairs)')


main()
