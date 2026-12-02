"""Two runs' tools/gg_check.py results side by side, view by view: what got worse, what got better.

    python -I tools/gg_compare.py <old folder> <new folder> [--step 0.3] [--prefix sw_]

Runs gg_check's own measures over both folders (the views are matched by their name after the run's tag) and prints the views whose
share of glass with no pane, of window glass without a pane, or of dry glass moved by more than --step points, and the views that
only one run has. Exit code: the number of views that got worse.
"""
import argparse
import glob
import os
import re
import sys

import numpy as np
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gg_check  # noqa: E402


def key_of(path):
    base = os.path.basename(path).lower()
    base = re.sub(r'_gameglass\.png$', '', base)
    return re.sub(r'^[a-z]?\d+[a-z]?_', '', base, count=1)


def measure(path):
    """(glass px, no pane %, window without a pane %, dry % or None) of one GameGlass view, as gg_check counts them."""
    pane, cyan, blue, near, bare = gg_check.classes(path)
    glass = pane | cyan | blue | bare
    n = int(glass.sum())
    if n < 2000:
        return n, None, None, None
    stem = re.sub(r'_gameglass\.png$', '', path, flags=re.I)
    dry = None
    mask_path = None
    for cand in (stem + '_mask.png', stem + '_Mask.png'):
        if os.path.exists(cand):
            mask_path = cand
            break
    if mask_path:
        m = gg_check.red(mask_path)
        if m.shape == glass.shape:
            d = gg_check.inner(glass & ~bare) & ~m
            plain = stem + '.png'
            if os.path.exists(plain) and d.sum() > 0:
                a = np.asarray(Image.open(plain).convert('RGB')).astype(np.float64)
                if a.shape[:2] == d.shape:
                    lum = 0.2126 * a[:, :, 0] + 0.7152 * a[:, :, 1] + 0.0722 * a[:, :, 2]
                    wet = glass & m
                    if wet.sum() > 1000 and np.median(lum[wet]) > 50.0:
                        d = d & ~(lum < 20.0)  # (black rubber or the glass's printed border: gg_check's own exception)
            dry = 100.0 * float(d.sum()) / n
    return n, 100.0 * float(blue.sum()) / n, 100.0 * float(bare.sum()) / n, dry


def views(folder, prefix):
    files = glob.glob(os.path.join(folder, '*_gameglass.png')) + glob.glob(os.path.join(folder, '*_GameGlass.png'))
    out = {}
    for f in files:
        k = key_of(f)
        if prefix and not k.startswith(prefix):
            continue
        out[k] = f
    return out


def fmt(v):
    return '  -  ' if v is None else '%5.1f' % v


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('old')
    ap.add_argument('new')
    ap.add_argument('--step', type=float, default=0.3)
    ap.add_argument('--prefix', default='')
    args = ap.parse_args()
    old, new = views(args.old, args.prefix), views(args.new, args.prefix)
    worse = better = same = 0
    print('%-62s %9s %9s   %-13s %-13s %-13s' % ('view', 'glass old', 'glass new', 'no pane', 'bare window', 'dry'))
    for k in sorted(set(old) & set(new)):
        a, b = measure(old[k]), measure(new[k])
        if a[1] is None and b[1] is None:
            continue
        deltas = []
        for i in (1, 2, 3):
            va = a[i] if a[i] is not None else 0.0
            vb = b[i] if b[i] is not None else 0.0
            deltas.append(vb - va)
        if max(abs(d) for d in deltas) <= args.step:
            same += 1
            continue
        tag = 'WORSE ' if max(deltas) > args.step else 'better'
        worse += tag == 'WORSE '
        better += tag == 'better'
        print('%s %-55s %9d %9d   %s>%s   %s>%s   %s>%s' % (tag, k[:55], a[0], b[0], fmt(a[1]), fmt(b[1]), fmt(a[2]), fmt(b[2]), fmt(a[3]), fmt(b[3])))
    only_old, only_new = sorted(set(old) - set(new)), sorted(set(new) - set(old))
    print('%d view(s) worse, %d better, %d the same (within %.1f points); %d only in the old run, %d only in the new' %
          (worse, better, same, args.step, len(only_old), len(only_new)))
    return min(worse, 100)


if __name__ == '__main__':
    sys.exit(main())
