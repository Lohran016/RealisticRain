# The game's glass of one view (a dump_calib file) against the plane of its largest flat part: how far each cell of glass stands
# from that plane, up the pane. Written 2026-11-11 for the DAF XF105's lip at the top of its windshield.
#   python lip_profile.py <dump> [columns]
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


def main():
    cam, w, h, cells = load(sys.argv[1])
    eye = np.array(cam[0:3]); right = np.array(cam[3:6]); up = np.array(cam[6:9]); fwd = np.array(cam[9:12])
    tanx, tany = cam[12], cam[13]
    z = cells[:, :, 0]
    ok = (z > 0.2) & (z < 3.0) & (cells[:, :, 1] > 0.6)
    vx = cells[:, :, 2] * tanx * z
    vy = cells[:, :, 3] * tany * z
    pts = eye[None, None, :] + vx[:, :, None] * right + vy[:, :, None] * up + z[:, :, None] * fwd
    P = pts[ok]
    print('cells of glass: %d of %d; view depth %.2f..%.2f m' % (len(P), w * h, z[ok].min(), z[ok].max()))
    rng = np.random.default_rng(1)
    best = None
    for _ in range(600):
        a, b, c = P[rng.choice(len(P), 3, replace=False)]
        n = np.cross(b - a, c - a)
        ln = np.linalg.norm(n)
        if ln < 1e-9:
            continue
        n /= ln
        if abs(n[2]) < 0.8:
            continue
        d = np.abs((P - a) @ n)
        cnt = int((d < 0.002).sum())
        if best is None or cnt > best[0]:
            best = (cnt, n, a)
    cnt, n, a = best
    inl = np.abs((P - a) @ n) < 0.002
    c0 = P[inl].mean(0)
    u_, s_, vt = np.linalg.svd(P[inl] - c0)
    n = vt[2]
    if (eye - c0) @ n < 0:
        n = -n
    print('plane: %d cells within 2 mm; normal (%.3f, %.3f, %.3f), toward the eye; eye %.2f m from it' % (cnt, n[0], n[1], n[2], (eye - c0) @ n))
    vax = np.array([0.0, 1.0, 0.0]) - n * n[1]
    vax /= np.linalg.norm(vax)
    uax = np.cross(vax, n)
    off = (pts - c0) @ n            # + toward the eye
    vv = (pts - c0) @ vax
    uu = (pts - c0) @ uax
    vtop = vv[ok & (np.abs(off) < 0.002)].max()
    print('flat part: up to v = %.3f m (0 below: the top of the cells within 2 mm of the plane)' % vtop)
    lip = ok & (off > 0.002)
    print('cells more than 2 mm in front of the plane: %d (%.1f %% of the glass); furthest %.1f mm' % (lip.sum(), 100.0 * lip.sum() / ok.sum(), 1000 * off[ok].max()))
    behind = ok & (off < -0.002)
    print('cells more than 2 mm behind it: %d; furthest %.1f mm' % (behind.sum(), 1000 * off[ok].min()))
    cols = [int(c) for c in sys.argv[2].split(',')] if len(sys.argv) > 2 else list(range(10, w, 25))
    for x in cols:
        rows = [y for y in range(h) if ok[y, x]]
        if not rows:
            continue
        print('column %d (u %.2f m): row, v from the flat top (mm), in front of the plane (mm), slope up the pane (m/m), share' % (x, uu[rows[0], x]))
        prev = None
        out = []
        for y in rows:
            v = 1000 * (vv[y, x] - vtop); o = 1000 * off[y, x]
            sl = ''
            if prev is not None and abs(prev[0] - v) > 1e-6:
                sl = '%.2f' % ((prev[1] - o) / (prev[0] - v))
            out.append((y, v, o, sl))
            prev = (v, o)
        shown = [r for r in out if r[1] > -60 and abs(r[2]) < 300]
        for r in shown[:40]:
            print('   %3d  %7.1f  %7.1f  %s  share %.2f' % (r[0], r[1], r[2], r[3], cells[r[0], x, 1]))


main()
