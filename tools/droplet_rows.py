"""Whether the droplets left behind running drops fall into rows, in a rain_lab frame of Debug.View=Droplets (red: droplet
cover, green: size left by the water, blue 0 on the glass).

A ladder of beads shows as even gaps along a track and no scatter across it. For each track at least `min_len` pixels long
this takes the droplets on it, sorted along the track: gap CV (standard deviation of the gaps over their mean, 0 for a ladder,
near 1 for droplets scattered at random) and scatter across the track, as a share of its width.
Usage: droplet_rows.py <frame png> [--min-len 160]"""
import sys

import numpy as np
from PIL import Image


def components(mask):
    """Connected regions of a boolean image (8 neighbours), each as an array of (y, x)."""
    left = set(zip(*map(np.ndarray.tolist, np.nonzero(mask))))
    regions = []
    while left:
        seed = left.pop()
        stack, region = [seed], [seed]
        while stack:
            y, x = stack.pop()
            for q in ((y + a, x + b) for a in (-1, 0, 1) for b in (-1, 0, 1)):
                if q in left:
                    left.remove(q)
                    stack.append(q)
                    region.append(q)
        regions.append(np.array(region, dtype=np.float64))
    return regions


def main():
    path = sys.argv[1]
    min_len = int(sys.argv[sys.argv.index('--min-len') + 1]) if '--min-len' in sys.argv else 160
    a = np.asarray(Image.open(path).convert('RGB'), dtype=np.float32)
    glass = a[..., 2] == 0
    track = glass & (a[..., 1] > 10)
    drops = components(glass & (a[..., 0] > 40))
    centres = np.array([d.mean(axis=0) for d in drops]).reshape(-1, 2)
    areas = np.array([len(d) for d in drops])
    tracks = components(track)
    owner = np.zeros(track.shape, dtype=np.int32)
    for t, pts in enumerate(tracks, start=1):
        owner[pts[:, 0].astype(int), pts[:, 1].astype(int)] = t
    cvs, across, per_100, counted = [], [], [], 0
    for t, pts in enumerate(tracks, start=1):
        if len(pts) < 200:
            continue
        mean = pts.mean(axis=0)
        _, _, axes = np.linalg.svd(pts[::7] - mean, full_matrices=False)
        along, side = axes[0], axes[1]
        extent = (pts - mean) @ along
        if extent.max() - extent.min() < min_len:
            continue
        inside = [i for i, c in enumerate(centres) if owner[int(c[0] + 0.5), int(c[1] + 0.5)] == t]
        if len(inside) < 8:
            continue
        c = centres[inside] - mean
        gaps = np.diff(np.sort(c @ along))
        width = 4.0 * ((pts - mean) @ side).std()
        cvs.append(gaps.std() / max(gaps.mean(), 1e-6))
        across.append((c @ side).std() / max(width, 1e-6))
        per_100.append(100.0 * len(inside) / (extent.max() - extent.min()))
        counted += len(inside)
    print(f'{len(drops)} droplets, median area {float(np.median(areas)) if len(drops) else 0:.1f} px; {len(cvs)} tracks with {counted} droplets')
    if cvs:
        print(f'gap CV median {np.median(cvs):.2f} (min {min(cvs):.2f}; ladder 0, random near 1), scatter across the track {np.median(across):.2f} of its width, '
              f'{np.median(per_100):.1f} droplets per 100 px of track')


main()
