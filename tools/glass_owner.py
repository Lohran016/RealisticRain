"""Which pane holds each pixel of the game's glass, compared between two runs of the same views (or two views of one run).

    python -I tools/glass_owner.py <old folder or GameGlass png> <new folder or GameGlass png> [--top 8] [--min 200]
                                   [--old-prefix nl_ --new-prefix sw_]

tools/gg_check.py measures glass left dry; it cannot see glass held by the WRONG pane - water is drawn there, just another pane's:
the crescent of the Mercedes New Actros 2014's door window that the windshield took (the user's report of 2026-11-15, session e361)
read 0.0 % in it, and its door glass, 1.9 m from the eye, lay past its depth cut as well. Here each pixel of a GameGlass view is
labelled by what holds it - a pane's own colour (its blue level: (slot + 1) / slots, so the label is that level, not the slot),
cyan (a pane's margin only), blue (a cover rule refused it), lime (window glass no pane holds), teal (beyond the windshield's frame),
covers (glass no pane reaches) - at any depth, and the two views are compared pixel by pixel: the views of a run repeat to a few
pixels (e344 against e357: 21 of 1.18 million), so what moved from one label to another is what the change did.

Folders are matched by the name after the run's tag (e361_gd_x_late_report_gameglass.png against e362_gd_x_late_report_gameglass.png).
Prints, per view: the pixels by label in each run, and the largest moves between labels with their boxes (x a..b, y c..d).
"""
import argparse
import glob
import os
import re
import sys

import numpy as np
from PIL import Image


def srgb_to_linear(c):
    c = c / 255.0
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4) * 255.0


def labels(path):
    """Per pixel: -1 no game glass (or the HUD), 0..255 a pane's blue level, 300 cyan, 301 blue, 302 lime, 303 teal, 304 covers."""
    a = np.asarray(Image.open(path).convert('RGB')).astype(np.int32)
    r, g, b = a[:, :, 0], a[:, :, 1], a[:, :, 2]
    out = np.full(r.shape, -1, dtype=np.int32)
    lin = srgb_to_linear(b.astype(np.float64))
    red = (r > 200) & (g > 20)                       # glass held or reached: red is 1, green its depth (no depth cut here)
    level = np.rint(lin).astype(np.int32)
    out[red & (lin > 8.0)] = level[red & (lin > 8.0)]
    out[red & (lin <= 8.0)] = 304
    out[(r < 60) & (g > 200) & (b > 200)] = 300
    out[(r < 60) & (g < 60) & (b > 200)] = 301
    out[(r > 90) & (r < 160) & (g > 225) & (b < 70)] = 302
    out[(r < 10) & (abs(g - 160) < 25) & (abs(b - 160) < 25)] = 303  # (0, 0.35, 0.35) sRGB-encoded: about 160
    return out


NAMES = {-1: 'none', 300: 'cyan', 301: 'blue', 302: 'lime', 303: 'teal', 304: 'covers'}


def name(v):
    return NAMES.get(v, 'pane@%d' % v)


def key_of(path):
    base = os.path.basename(path).lower()
    base = re.sub(r'_gameglass\.png$', '', base)
    return re.sub(r'^[a-z]?\d+[a-z]?_', '', base, count=1)  # the run's tag (e361_, a338b_)


def gameglass_files(where):
    if os.path.isfile(where):
        return {key_of(where): where}
    files = glob.glob(os.path.join(where, '*_gameglass.png')) + glob.glob(os.path.join(where, '*_GameGlass.png'))
    return {key_of(f): f for f in files}


def compare(old_path, new_path, top, minimum):
    a, b = labels(old_path), labels(new_path)
    if a.shape != b.shape:
        print('  sizes differ: %s against %s' % (a.shape, b.shape))
        return 0
    glass_a, glass_b = int((a >= 0).sum()), int((b >= 0).sum())
    print('  glass: %d px old, %d px new' % (glass_a, glass_b))
    for tag, m in (('old', a), ('new', b)):
        vals, counts = np.unique(m[m >= 0], return_counts=True)
        print('  %s: %s' % (tag, ', '.join('%s %d' % (name(int(v)), int(c)) for v, c in sorted(zip(vals, counts), key=lambda t: -t[1]))))
    moved = (a != b) & ((a >= 0) | (b >= 0))
    pairs = (a[moved].astype(np.int64) + 1) * 1000 + (b[moved].astype(np.int64) + 1)  # (labels -1..304 packed as 0..305)
    if pairs.size == 0:
        print('  no pixel changed hands')
        return 0
    vals, counts = np.unique(pairs, return_counts=True)
    order = np.argsort(-counts)
    big = 0
    for i in order[:top]:
        c = int(counts[i])
        if c < minimum:
            break
        va, vb = int(vals[i] // 1000) - 1, int(vals[i] % 1000) - 1
        ys, xs = np.nonzero(moved & (a == va) & (b == vb))
        print('  %-10s -> %-10s %7d px  (x %d..%d, y %d..%d)' % (name(va), name(vb), c, xs.min(), xs.max(), ys.min(), ys.max()))
        big += 1
    return big


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('old')
    ap.add_argument('new')
    ap.add_argument('--top', type=int, default=8)
    ap.add_argument('--min', type=int, default=200, help='smallest move printed (px)')
    ap.add_argument('--old-prefix', default='', help="only the old run's views whose name starts with this (after the tag) ...")
    ap.add_argument('--new-prefix', default='', help='... each against the new view named with this prefix in its place (an A/B inside one run)')
    args = ap.parse_args()
    old, new = gameglass_files(args.old), gameglass_files(args.new)
    if args.old_prefix:
        old = {args.new_prefix + k[len(args.old_prefix):]: f for k, f in old.items() if k.startswith(args.old_prefix)}
    if len(old) == 1 and len(new) == 1:
        pairs = [(next(iter(old.values())), next(iter(new.values())))]
    else:
        pairs = [(old[k], new[k]) for k in sorted(old) if k in new]
    if not pairs:
        print('no GameGlass views in common')
        return 1
    moves = 0
    for o, n in pairs:
        print('%s  (%s -> %s)' % (key_of(n), os.path.basename(o), os.path.basename(n)))
        moves += compare(o, n, args.top, args.min)
    print('%d view(s) compared, %d move(s) of %d px or more' % (len(pairs), moves, args.min))
    return 0


if __name__ == '__main__':
    sys.exit(main())
