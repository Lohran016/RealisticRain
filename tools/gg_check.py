"""Checks every view of a test run for glass left dry: the game's glass (the GameGlass view: each pane slot's colour where a pane holds
it, cyan where a pane reaches it only by its margin, blue where no pane does) against the water (the Mask view: red where water goes).

    python -I tools/gg_check.py <folder> [--limit 1.0]

For each <name>_gameglass.png (or _GameGlass) with a <name>_mask.png beside it: the share of the game's glass that no pane holds and
the share the water does not reach, with the box of that dry glass. A view past --limit (percent of its glass) is marked FAIL, and the
exit code is the number of such views. Written after the user found the bottom of a bus door without water in a picture the run had
passed (2026-11-13): the run took no GameGlass view and nothing compared the two.
"""
import argparse
import glob
import os
import sys

import numpy as np
from PIL import Image


def srgb_to_linear(c):
    c = c / 255.0
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4) * 255.0


def classes(path):
    a = np.asarray(Image.open(path).convert('RGB')).astype(np.int32)
    r, g, b = a[:, :, 0], a[:, :, 1], a[:, :, 2]
    cyan = (r < 60) & (g > 200) & (b > 200)
    blue = (r < 60) & (g < 60) & (b > 200)
    red = (r > 200) & (g > 50) & (g < 170)  # the game's glass (the HUD's white and orange stay out)
    lin = srgb_to_linear(b.astype(np.float64))
    pane = red & (lin > 8.0)                # held by a pane: blue = (slot + 1) / slots
    near = red & (lin <= 8.0)               # no pane within reach: a gauge's or a screen's glass, a mirror's, another vehicle's
    # lime: window glass no pane holds (the outside behind it; since 2026-11-14 - before, it was part of `near`)
    bare = (r > 90) & (r < 160) & (g > 225) & (b < 70)
    return pane, cyan, blue, near, bare


def inner(m, px=2):
    """The mask without its outer px pixels: a glass edge's antialiased pixels are neither the pane's colour nor the water's."""
    out = m.copy()
    for _ in range(px):
        o = out.copy()
        o[1:, :] &= out[:-1, :]
        o[:-1, :] &= out[1:, :]
        o[:, 1:] &= out[:, :-1]
        o[:, :-1] &= out[:, 1:]
        out = o
    return out


def red(path):
    a = np.asarray(Image.open(path).convert('RGB')).astype(np.int32)
    return (a[:, :, 0] > 170) & (a[:, :, 1] < 90) & (a[:, :, 2] < 90)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('folder')
    ap.add_argument('--limit', type=float, default=1.0)
    ap.add_argument('--pictures', action='store_true', help='write <name>_dry.png: the dry glass in magenta over the plain picture')
    args = ap.parse_args()
    files = sorted(set(glob.glob(os.path.join(args.folder, '*_gameglass.png')) + glob.glob(os.path.join(args.folder, '*_GameGlass.png'))))
    fails = 0
    for gg in files:
        stem = gg[: -len('_gameglass.png')]
        mask = next((p for p in (stem + '_mask.png', stem + '_Mask.png') if os.path.exists(p)), None)
        pane, cyan, blue, near, bare = classes(gg)
        glass = pane | cyan | blue | bare
        n = int(glass.sum())
        name = os.path.basename(stem)
        if n < 2000:
            print('%-48s little glass in view (%d px)' % (name, n))
            continue
        nopane = 100.0 * blue.sum() / n
        margin = 100.0 * cyan.sum() / n
        # (cyan: a pane's margin only - it takes the water mirrored from inside its edge since 2026-11-13; the dry share tells)
        barepct = 100.0 * bare.sum() / n
        line = '%-48s glass %7d px; no pane %5.1f %%; margin only %4.1f %%; window without a pane %5.1f %%; covers %4.1f %%' % (
            name, n, nopane, margin, barepct, 100.0 * near.sum() / max(n, 1))
        worst = max(nopane if mask else max(nopane, margin), barepct)
        if mask:
            m = red(mask)
            if m.shape == glass.shape:
                dry = inner(glass & ~bare) & ~m
                # Dry glass that is BLACK in the plain picture while the wet glass shows the daylight is the glass's own border - its
                # rubber, or the black print along its edge (the Volvo VNL 2018's door glass: median 9 of 255 against 87 on the wet
                # glass, session a343) - which the composite leaves without water on purpose (DoorGlassRim). Told apart, not failed.
                darkpct = 0.0
                if os.path.exists(stem + '.png') and dry.sum() > 0:
                    plain = np.asarray(Image.open(stem + '.png').convert('RGB')).astype(np.float64)
                    if plain.shape[:2] == dry.shape:
                        lum = 0.2126 * plain[:, :, 0] + 0.7152 * plain[:, :, 1] + 0.0722 * plain[:, :, 2]
                        wet = glass & m
                        if wet.sum() > 1000 and np.median(lum[wet]) > 50.0:
                            dark = dry & (lum < 20.0)
                            darkpct = 100.0 * dark.sum() / n
                            dry = dry & ~dark
                drypct = 100.0 * dry.sum() / n
                worst = max(worst, drypct)
                line += '; dry %5.1f %%' % drypct
                if darkpct > 0.05:
                    line += ' (+ %.1f %% black: rubber or the glass\'s printed border)' % darkpct
                if args.pictures and os.path.exists(stem + '.png'):
                    base = np.asarray(Image.open(stem + '.png').convert('RGB')).copy()
                    if base.shape[:2] == dry.shape:
                        base[dry] = [255, 0, 255]
                        Image.fromarray(base).save(stem + '_dry.png')
                if dry.sum() > 0:
                    ys, xs = np.nonzero(dry)
                    line += ' (x %d..%d, y %d..%d)' % (xs.min(), xs.max(), ys.min(), ys.max())
        bad = worst > args.limit
        fails += bad
        print(('FAIL ' if bad else 'ok   ') + line)
    print('%d view(s) past %.1f %%' % (fails, args.limit))
    sys.exit(min(fails, 100))


if __name__ == '__main__':
    main()
