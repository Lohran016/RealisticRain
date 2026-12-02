# Lip look-shots: per picture, how many pixels the lip rule touched in a band (a real lip) and how many loose or in one-pixel
# lines (the glass's rim), with the search's outcome. lip_bands.py '<out>/*_lip.png'
import glob
import os
import sys

import numpy as np
from PIL import Image

tot = {}
for pat in sys.argv[1:]:
    for p in sorted(glob.glob(pat)):
        k = p[:-8]
        if not os.path.exists(k + '.png'):
            continue
        a = np.asarray(Image.open(p).convert('RGB')).astype(int)
        b = np.asarray(Image.open(k + '.png').convert('RGB')).astype(int)
        painted = np.abs(a - b).max(2) > 8
        r, g, bl = a[..., 0], a[..., 1], a[..., 2]
        lip = painted & (r > 0) & ((abs(g - 255) <= 1) | (abs(g - 188) <= 2) | (abs(g - 108) <= 2))
        glass = painted & (r == 0) & (g == 0)
        kk = np.zeros(lip.shape, int)
        for dy in range(-2, 3):
            for dx in range(-2, 3):
                kk += np.roll(np.roll(lip, dy, 0), dx, 1)
        band = lip & (kk >= 11)
        n = int(lip.sum())
        car = int((band & (abs(g - 255) <= 1)).sum())
        lean = bl[glass] / 255 * 0.30 if glass.any() else np.array([0.0])
        name = os.path.basename(k).split('_', 1)[1]
        truck = name.rsplit('_v', 1)[0]
        t = tot.setdefault(truck, [0, 0, 0, 0.0])
        t[0] += int(band.sum()); t[1] += n - int(band.sum()); t[2] += car; t[3] = max(t[3], float(np.percentile(lean, 99)))
        print(f"{name:44s} glass {int(glass.sum()):8d} px, lean p99 {np.percentile(lean, 99):.3f} | band {int(band.sum()):6d} px" +
              (f" ({100.0 * car / band.sum():.1f} % carried on)" if band.sum() else '') + f" | rim or loose {n - int(band.sum()):5d} px")
print()
for truck, t in tot.items():
    print(f"{truck:40s} band {t[0]:6d} px" + (f" ({100.0 * t[2] / t[0]:.1f} % carried on)" if t[0] else '') + f", rim or loose {t[1]:5d} px, lean p99 up to {t[3]:.3f}")
