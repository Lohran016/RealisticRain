"""Checks every view of a test run for cuts in the interior condensation's veil: the game's glass a pane holds (the GameGlass view)
against the veil (the Fog view: red = the veil the condensation is drawn with, linear). With the glass fogged all over (the harness's
`fog 1`), every pixel of a pane's glass should carry the veil; a pixel of such glass with almost none, while the veil over that
view's glass is thick, is a cut.

    python -I tools/fog_check.py <folder> [--limit 1.0] [--pictures]

For each <name>_gameglass.png with a <name>_fog.png beside it: the share of the pane-held glass whose veil is under a fifth of the
view's median veil, with the box of those pixels; FAIL past --limit (percent), exit code = the FAIL count. --pictures writes
<name>_veilcut.png: the cut glass in magenta over the plain picture. Written 2026-11-14 night for the user's "em alguns caminhões a
condensação fica falhando ou com cortes".
"""
import argparse
import glob
import os
import sys

import numpy as np
from PIL import Image


def srgb_to_linear(c):
    c = c / 255.0
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def pane_glass(path):
    a = np.asarray(Image.open(path).convert('RGB')).astype(np.int32)
    r, g, b = a[:, :, 0], a[:, :, 1], a[:, :, 2]
    red = (r > 200) & (g > 50) & (g < 170)
    return red & (srgb_to_linear(b.astype(np.float64)) * 255.0 > 8.0)


def inner(m, px=3):
    out = m.copy()
    for _ in range(px):
        o = out.copy()
        o[1:, :] &= out[:-1, :]
        o[:-1, :] &= out[1:, :]
        o[:, 1:] &= out[:, :-1]
        o[:, :-1] &= out[:, 1:]
        out = o
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('folder')
    ap.add_argument('--limit', type=float, default=1.0)
    ap.add_argument('--pictures', action='store_true')
    args = ap.parse_args()
    files = sorted(set(glob.glob(os.path.join(args.folder, '*_gameglass.png')) + glob.glob(os.path.join(args.folder, '*_GameGlass.png'))))
    fails = 0
    for gg in files:
        stem = gg[: -len('_gameglass.png')]
        fog = next((p for p in (stem + '_fog.png', stem + '_Fog.png') if os.path.exists(p)), None)
        if not fog:
            continue
        glass = inner(pane_glass(gg))
        n = int(glass.sum())
        name = os.path.basename(stem)
        if n < 4000:
            print('%-52s little glass in view (%d px)' % (name, n))
            continue
        veil = srgb_to_linear(np.asarray(Image.open(fog).convert('RGB')).astype(np.float64)[:, :, 0])
        if veil.shape != glass.shape:
            print('%-52s sizes differ' % name)
            continue
        med = float(np.median(veil[glass]))
        if med < 0.05:
            print('%-52s no veil on the glass (median %.3f): the condensation is not on' % (name, med))
            continue
        cut = glass & (veil < 0.2 * med)
        pct = 100.0 * cut.sum() / n
        line = '%-52s glass %7d px; veil median %.2f; cut %5.2f %%' % (name, n, med, pct)
        if cut.sum() > 0:
            ys, xs = np.nonzero(cut)
            line += ' (x %d..%d, y %d..%d)' % (xs.min(), xs.max(), ys.min(), ys.max())
            if args.pictures and os.path.exists(stem + '.png'):
                base = np.asarray(Image.open(stem + '.png').convert('RGB')).copy()
                if base.shape[:2] == cut.shape:
                    base[cut] = [255, 0, 255]
                    Image.fromarray(base).save(stem + '_veilcut.png')
        bad = pct > args.limit
        fails += bad
        print(('FAIL ' if bad else 'ok   ') + line)
    print('%d view(s) past %.1f %%' % (fails, args.limit))
    sys.exit(min(fails, 100))


if __name__ == '__main__':
    main()
