# Which windshields have glass leaning enough for the lip rule (shaders/composite.hlsl: lean over 0.30 m/m up the pane)?
# From the sweep's dump_calib files: per dump, the windshield's plane and the lean of every cell of glass near it.
#   python lip_scan.py <folder> <view,view,...> [keys.txt]
import glob
import os
import sys

import numpy as np


def load(path):
    lines = open(path).read().split('\n')
    cam = [float(x) for x in lines[2].split()]
    w, h = [int(x) for x in lines[3].split()]
    gi = lines.index('glass')
    cells = np.zeros((h, w, 5))
    for y in range(h):
        row = lines[gi + 1 + y].split()
        for x in range(w):
            cells[y, x] = [float(v) for v in row[x].split(',')]
    return cam, w, h, cells


def scan(path):
    cam, w, h, cells = load(path)
    eye = np.array(cam[0:3]); right = np.array(cam[3:6]); up = np.array(cam[6:9]); fwd = np.array(cam[9:12])
    tanx, tany = cam[12], cam[13]
    z = cells[:, :, 0]
    ok = (z > 0.2) & (z < 3.0) & (cells[:, :, 1] > 0.6)
    if ok.sum() < 200:
        return None
    vx = cells[:, :, 2] * tanx * z
    vy = cells[:, :, 3] * tany * z
    pts = eye[None, None, :] + vx[:, :, None] * right + vy[:, :, None] * up + z[:, :, None] * fwd
    P = pts[ok]
    rng = np.random.default_rng(1)
    best = None
    for _ in range(500):
        a, b, c = P[rng.choice(len(P), 3, replace=False)]
        n = np.cross(b - a, c - a)
        ln = np.linalg.norm(n)
        if ln < 1e-9:
            continue
        n /= ln
        if abs(n[2]) < 0.8:
            continue
        cnt = int((np.abs((P - a) @ n) < 0.004).sum())
        if best is None or cnt > best[0]:
            best = (cnt, n, a)
    if best is None or best[0] < 0.2 * len(P):
        return None
    cnt, n, a = best
    inl = np.abs((P - a) @ n) < 0.004
    c0 = P[inl].mean(0)
    n = np.linalg.svd(P[inl] - c0)[2][2]
    if (eye - c0) @ n < 0:
        n = -n
    vax = np.array([0.0, 1.0, 0.0]) - n * n[1]
    vax /= np.linalg.norm(vax)
    off = (pts - c0) @ n
    vv = (pts - c0) @ vax
    near = ok & (np.abs(off) < 0.25)
    # lean between vertical neighbours (rows run down the picture: row y is above row y + 1)
    a_ok = near[:-1] & near[1:]
    dv = vv[:-1] - vv[1:]
    do = off[:-1] - off[1:]
    lean = np.where(a_ok & (dv > 1e-4), do / np.maximum(dv, 1e-4), 0.0)
    pairs = int((a_ok & (dv > 1e-4)).sum())
    over = a_ok & (dv > 1e-4) & (lean > 0.30)
    back = a_ok & (dv > 1e-4) & (lean < -0.30)
    vtop = vv[ok & (np.abs(off) < 0.004)].max()
    res = {'cells': int(near.sum()), 'pairs': pairs, 'over': int(over.sum()), 'back': int(back.sum()),
           'p99': float(np.percentile(np.abs(lean[a_ok & (dv > 1e-4)]), 99)) if pairs else 0.0,
           'max': float(lean[a_ok & (dv > 1e-4)].max()) if pairs else 0.0}
    if over.any():
        ys, xs = np.nonzero(over)
        vrel = 1000.0 * (vv[:-1][over] - vtop)
        # how many columns have such a cell, and how tall the leaning part is (cells in a column)
        cols = np.unique(xs)
        res['cols'] = len(cols)
        res['tall'] = float(np.mean([np.sum(xs == c) for c in cols]))
        res['v'] = (float(vrel.min()), float(np.median(vrel)), float(vrel.max()))
        res['front'] = float(1000.0 * off[:-1][over].max())
        # cells with ordinary glass (lean under 0.15) of the pane ABOVE them in their column: leaning glass inside the pane
        inside = 0
        for y, x in zip(ys, xs):
            above = (np.abs(lean[:y, x]) < 0.15) & a_ok[:y, x] & (dv[:y, x] > 1e-4)
            if above.sum() >= 3:
                inside += 1
        res['inside'] = inside
    return res


folder, views = sys.argv[1], sys.argv[2].split(',')
keys = None
if len(sys.argv) > 3:
    keys = [k.strip() for k in open(sys.argv[3]).read().replace(',', '\n').split('\n') if k.strip()]
tag = os.path.basename(folder.rstrip('/\\')).replace('outs', 's')
names = sorted({os.path.basename(p).split('_calib_')[0].replace(tag + '_', '') for p in glob.glob(os.path.join(folder, '*_calib_*.txt'))})
for key in names:
    if keys and key not in keys:
        continue
    line = f'{key:36s}'
    flag = False
    for v in views:
        p = os.path.join(folder, f'{tag}_{key}_calib_{v}.txt')
        if not os.path.exists(p):
            line += f' | {v}: -'
            continue
        r = scan(p)
        if r is None:
            line += f' | {v}: no windshield plane'
            continue
        line += f" | {v}: p99 {r['p99']:.2f} max {r['max']:.2f}, over 0.30: {r['over']} of {r['pairs']}"
        if r['over']:
            flag = flag or r['over'] >= 8
            line += f" ({r['cols']} cols, {r['tall']:.1f} tall, v {r['v'][0]:.0f}..{r['v'][2]:.0f} mm from the flat top, up to {r['front']:.0f} mm in front, inside the pane {r['inside']})"
        if r['back']:
            line += f", under -0.30: {r['back']}"
    print(('LIP  ' if flag else '     ') + line)
