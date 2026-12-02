# dump_wiper_angles CSVs: frames where the fed sweep runs against the stroke in mid-stroke (the water carried is dropped behind
# the blade), and breaks between one frame's sweep and the next (a strip not swept).
import sys, csv, math, glob, os
from collections import defaultdict

def wrap(a): return a - 2 * math.pi * math.floor((a + math.pi) / (2 * math.pi))

def analyse(path):
    rows = defaultdict(list)
    with open(path, newline='') as f:
        for r in csv.DictReader(f):
            if r.get('game_running') in (None, ''): continue  # a row still being written
            rows[int(r['arm'])].append(r)
    out = []
    for arm, rs in sorted(rows.items()):
        t = [float(r['time']) for r in rs]
        fed = [int(r['fed']) for r in rs]
        ga = [float(r['game_angle']) for r in rs]
        sf = [float(r['sweep_from']) for r in rs]
        se = [float(r['sweep_end']) for r in rs]
        lo = [float(r['stroke_lo']) for r in rs]
        hi = [float(r['stroke_hi']) for r in rs]
        n = len(rs)
        first_fed = next((i for i in range(n) if fed[i] & 1), None)
        moving = [i for i in range(1, n) if fed[i] & 1 and fed[i - 1] & 1 and abs(wrap(ga[i] - ga[i - 1])) > 1e-4]
        back, breaks, refits = [], [], []
        for i in range(6, n - 6):
            if not (fed[i] & 1 and fed[i - 1] & 1): continue
            # the stroke's direction around this frame: the game's angle over +-5 frames, this frame left out
            d = [wrap(ga[j] - ga[j - 1]) for j in range(i - 4, i + 6) if j != i and fed[j] & 1 and fed[j - 1] & 1]
            if len(d) < 6: continue
            pos = sum(1 for x in d if x > 2e-4); neg = sum(1 for x in d if x < -2e-4)
            sw = wrap(se[i] - sf[i])
            if (pos >= len(d) - 1 and sw < -0.003) or (neg >= len(d) - 1 and sw > 0.003):
                back.append((t[i], sw, sorted(d)[len(d) // 2]))
            br = wrap(sf[i] - se[i - 1])
            if abs(br) > 0.004 and (pos >= len(d) - 1 or neg >= len(d) - 1):
                breaks.append((t[i], br))
            if abs(lo[i] - lo[i - 1]) > 1e-4 or abs(hi[i] - hi[i - 1]) > 1e-4:
                turning = abs(sorted(d, key=abs)[len(d) // 2])
                refits.append((t[i], turning))
        span = (min(ga[i] for i in moving), max(ga[i] for i in moving)) if moving else (0, 0)
        out.append((arm, n, first_fed, len(moving), span, back, breaks, refits, t))
    return out

for pat in sys.argv[1:]:
    for path in sorted(glob.glob(pat)):
        print('==', os.path.basename(path))
        for arm, n, ff, mv, span, back, breaks, refits, t in analyse(path):
            mid = [r for r in refits if r[1] > 0.004]
            print(f'  arm {arm}: {n} rows, {mv} frames moving, game angle {math.degrees(span[0]):.0f}..{math.degrees(span[1]):.0f} deg; '
                  f'sweeps against the stroke: {len(back)}; breaks in the sweep: {len(breaks)}; stroke changed {len(refits)}x, {len(mid)} in mid-stroke')
            for b in back[:6]: print(f'      against the stroke at {b[0]:.3f} s: sweep {b[1]:+.4f} rad, turn about {b[2]:+.4f}/frame')
            for b in breaks[:6]: print(f'      break at {b[0]:.3f} s: {b[1]:+.4f} rad')
            for r in mid[:6]: print(f'      stroke changed at {r[0]:.3f} s while turning {r[1]:.4f} rad/frame')
