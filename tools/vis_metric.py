"""How much of the scene survives behind the water, by size of detail, in a rain_lab recording.

Edge energy is fooled by the water itself: every drop's outline counts as detail. Here each frame is compared with the dry
background band by band: T is the regression gain of the wet band on the dry band, the share of the scene's own detail at that scale
that still arrives; drops and streaks do not correlate with the scene, so they do not raise it. They show up in N, the energy in the
band that does not come from the scene, relative to the scene's.

Bands by the width of the detail, in arcmin of view (1080p: 1 arcmin = 0.27 px): 30', 10' (the strokes of 20/200 letters), 5'.
Also veil (coarse contrast left) and brightness.
Usage: vis_metric.py <dry background png> <run dir with rec0_*.png> [--label text] [--delete] [--every n]"""
import glob
import os
import sys

import numpy as np
from PIL import Image

CROP = (560, 150, 1240, 500)  # 1920x1080: the driver's view through the windshield
BANDS = (('30', 30.0), ('10', 10.0), ('5', 5.0))
ARCMIN_PX = 0.27


def load(path):
    return np.asarray(Image.open(path).convert('L').crop(CROP), dtype=np.float32) / 255.0


def gaussian_ft(shape, sigma):
    fy = np.fft.fftfreq(shape[0])[:, None]
    fx = np.fft.rfftfreq(shape[1])[None, :]
    return np.exp(-2.0 * (np.pi * sigma) ** 2 * (fx * fx + fy * fy))


class Bands:
    def __init__(self, shape):
        self.filters = []
        for name, arcmin in BANDS:
            w = arcmin * ARCMIN_PX / 2.0  # a detail of width w is the band around sigma ~ w
            self.filters.append((name, gaussian_ft(shape, max(w * 0.5, 0.35)) - gaussian_ft(shape, w * 2.0)))

    def split(self, a):
        f = np.fft.rfft2(a - a.mean())
        return [np.fft.irfft2(f * g, s=a.shape) for _, g in self.filters]


args = sys.argv[1:]
delete = '--delete' in args
if delete:
    args.remove('--delete')
label, every = None, 1
if '--label' in args:
    i = args.index('--label')
    label = args[i + 1]
    del args[i:i + 2]
if '--every' in args:
    i = args.index('--every')
    every = int(args[i + 1])
    del args[i:i + 2]
bg_path, run = args[0], args[1]
dry = load(bg_path)
frames = sorted(glob.glob(run + '/rec0_*.png'))
if not frames:
    print(label or run, 'no frames')
    sys.exit(0)
bands = Bands(dry.shape)
dry_b = bands.split(dry)
T = [[] for _ in BANDS]
N = [[] for _ in BANDS]
veil, bright = [], []
for f in frames[::every]:
    a = load(f)
    wet_b = bands.split(a)
    for i, (d, w) in enumerate(zip(dry_b, wet_b)):
        dd = float((d * d).sum())
        t = float((d * w).sum()) / dd
        T[i].append(t)
        N[i].append(float(((w - t * d) ** 2).sum()) / dd)
    veil.append(float(a.std()) / float(dry.std()))
    bright.append(float(a.mean()) / float(dry.mean()))
txt = '  '.join(f"T{b[0]}' {100 * np.mean(T[i]):5.1f} (p90 {100 * np.percentile(T[i], 90):5.1f}) N {100 * np.mean(N[i]):5.1f}" for i, b in enumerate(BANDS))
print(f'{label or os.path.basename(run):20s} {txt}  contrast {100 * np.mean(veil):5.1f} bright {100 * np.mean(bright):5.1f}')
if delete:
    for f in frames:
        os.remove(f)
