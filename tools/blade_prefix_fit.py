# Arms fitted from the first X degrees of a stroke, judged over the whole stroke (dump_game_blades CSVs).
import sys, math, re
import numpy as np

def load(path):
    m = None; lanes = {}
    for l in open(path, encoding='utf-8', errors='replace'):
        if l.startswith('# truck'):
            q = re.search(r'pane->glass m ([-\d.]+) ([-\d.]+) ([-\d.]+) ([-\d.]+) b ([-\d.]+) ([-\d.]+)', l)
            m = [float(x) for x in q.groups()]
        elif l[0].isdigit():
            p = l.strip().split(',')
            lanes.setdefault(int(p[0]), []).append([float(x) for x in p[1:5]])
    return m, {k: np.array(v) for k, v in lanes.items()}

def circle(mid):
    A = np.c_[2 * mid, np.ones(len(mid))]
    b = (mid ** 2).sum(1)
    x, *_ = np.linalg.lstsq(A, b, rcond=None)
    c = x[:2]; r = math.sqrt(max(x[2] + c @ c, 0))
    rms = math.sqrt(np.mean((np.linalg.norm(mid - c, axis=1) - r) ** 2))
    return c, r, rms

def cross(u, v): return u[..., 0] * v[..., 1] - u[..., 1] * v[..., 0]

def orient(a, b, p):
    mid = 0.5 * (a + b)
    u = (b - a) / np.linalg.norm(b - a, axis=1)[:, None]
    flip = ((mid - p) * u).sum(1) < 0
    a2 = np.where(flip[:, None], b, a); b2 = np.where(flip[:, None], a, b)
    u2 = np.where(flip[:, None], -u, u)
    return a2, b2, u2

def model(a, b, p):
    a2, b2, u = orient(a, b, p)
    off = float(np.mean(cross(u, a2 - p)))
    inner = float(np.min(np.linalg.norm(a2 - p, axis=1))); outer = float(np.max(np.linalg.norm(b2 - p, axis=1)))
    return off, inner, outer

def angle_through(mid, p, off):
    rel = mid - p
    r = np.maximum(np.linalg.norm(rel, axis=1), abs(off) + 1e-6)
    return np.arctan2(rel[:, 1], rel[:, 0]) - np.arcsin(np.clip(off / r, -1, 1))

def judge(a, b, p, off, inner, outer):
    a2, b2, u = orient(a, b, p)
    mid = 0.5 * (a + b)
    th = angle_through(mid, p, off)
    um = np.c_[np.cos(th), np.sin(th)]; nm = np.c_[-um[:, 1], um[:, 0]]
    sa = math.sqrt(max(inner ** 2 - off ** 2, 0)); sb = math.sqrt(max(outer ** 2 - off ** 2, 0))
    am = p + sa * um + off * nm; bm = p + sb * um + off * nm
    # the model's wall is a line: how far the real ends lie off that LINE (across it), and along it
    da = np.abs(cross(um, a2 - am)); db = np.abs(cross(um, b2 - bm))
    tilt = np.degrees(np.arcsin(np.clip(cross(um, u), -1, 1)))
    return th, np.maximum(da, db), tilt

for path in sys.argv[1:]:
    m, lanes = load(path)
    print('==', path.split('/')[-1])
    for k, s in sorted(lanes.items()):
        a = np.c_[m[0] * s[:, 0] + m[1] * s[:, 1] + m[4], m[2] * s[:, 0] + m[3] * s[:, 1] + m[5]]
        e = s[:, :2] + s[:, 2:]
        b = np.c_[m[0] * e[:, 0] + m[1] * e[:, 1] + m[4], m[2] * e[:, 0] + m[3] * e[:, 1] + m[5]]
        mid = 0.5 * (a + b)
        pF, rF, rmsF = circle(mid)
        offF, inF, outF = model(a, b, pF)
        thF, gapF, tiltF = judge(a, b, pF, offF, inF, outF)
        th0 = thF - thF.mean(); th0 = (th0 + math.pi) % (2 * math.pi) - math.pi + thF.mean()
        lo, hi = th0.min(), th0.max()
        park_lo = mid[np.argmin(th0), 1] <= mid[np.argmax(th0), 1]
        prog = np.degrees(th0 - lo) if park_lo else np.degrees(hi - th0)   # degrees from park
        span = math.degrees(hi - lo)
        print(f' lane {k}: {len(s)} samples, stroke {span:.0f} deg, final pivot ({pF[0]:+.3f}, {pF[1]:+.3f}) off {offF:+.3f} r {inF:.3f}..{outF:.3f}; whole-stroke model: ends off its wall p95 {np.percentile(gapF,95)*1000:.1f} mm max {gapF.max()*1000:.1f}')
        for X in (8, 12, 16, 20, 30, 45, 60):
            sel = prog <= X
            if sel.sum() < 12: print(f'   first {X:2d} deg: {sel.sum()} samples'); continue
            p, r, rms = circle(mid[sel])
            off, inn, out = model(a[sel], b[sel], p)
            th, gap, tilt = judge(a, b, p, off, inn, out)
            seen = gap[sel]; rest = gap[~sel]; far = gap[prog >= span - 10]
            print(f'   first {X:2d} deg ({sel.sum():4d} samples): pivot {np.linalg.norm(p-pF)*1000:6.1f} mm from final, off {off:+.3f}; ends off the wall: in the arc seen max {seen.max()*1000:5.1f} mm, beyond it p50 {np.median(rest)*1000:5.1f} max {rest.max()*1000:5.1f}, last 10 deg max {far.max()*1000:5.1f}; tilt at the far end {abs(tilt[prog >= span - 10]).max():.1f} deg')
