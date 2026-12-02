# Numbers of a wiper run for the write-up: summary164.py <out folder> [csv suffix: wb1|fs]
# Per truck: the first arms (early or whole, degrees seen), the first sweep fed, sweeps against the stroke and breaks.
import csv
import glob
import math
import os
import re
import sys
from collections import defaultdict

d = sys.argv[1]
suffix = sys.argv[2] if len(sys.argv) > 2 else 'wb1'


def wrap(a):
    return a - 2 * math.pi * math.floor((a + math.pi) / (2 * math.pi))


def faults(path):
    rows = defaultdict(list)
    with open(path, newline='') as f:
        for r in csv.DictReader(f):
            if r.get('game_running') in (None, ''):
                continue
            rows[int(r['arm'])].append(r)
    back, breaks, first = 0, [], None
    for arm, rs in rows.items():
        fed = [int(r['fed']) for r in rs]
        ga = [float(r['game_angle']) for r in rs]
        sf = [float(r['sweep_from']) for r in rs]
        se = [float(r['sweep_end']) for r in rs]
        n = len(rs)
        if arm == 0:
            for i in range(n):
                if fed[i] & 1 and (abs(se[i] - sf[i]) > 0.01 or abs(float(rs[i]['turn'])) > 1e-4):
                    first = (math.degrees(ga[i]) - math.degrees(float(rs[i]['stroke_lo'])) if float(rs[i]['stroke_hi']) > float(rs[i]['stroke_lo']) else math.degrees(ga[i]))
                    first = math.degrees(abs(wrap(ga[i] - sf[i])))
                    break
        for i in range(6, n - 6):
            if not (fed[i] & 1 and fed[i - 1] & 1):
                continue
            dd = [wrap(ga[j] - ga[j - 1]) for j in range(i - 4, i + 6) if j != i and fed[j] & 1 and fed[j - 1] & 1]
            if len(dd) < 6:
                continue
            pos = sum(1 for x in dd if x > 2e-4)
            neg = sum(1 for x in dd if x < -2e-4)
            sw = wrap(se[i] - sf[i])
            if (pos >= len(dd) - 1 and sw < -0.003) or (neg >= len(dd) - 1 and sw > 0.003):
                back += 1
            br = wrap(sf[i] - se[i - 1])
            if abs(br) > 0.004 and (pos >= len(dd) - 1 or neg >= len(dd) - 1):
                breaks.append(abs(br))
    return back, breaks, first


total_back, all_breaks, firsts, earlies, wholes = 0, [], [], [], []
logs = sorted(glob.glob(os.path.join(d, '*_wblog.txt')) + glob.glob(os.path.join(d, '*_fslog.txt')))
for log in logs:
    key = os.path.basename(log).split('_', 1)[1].replace('_wblog.txt', '').replace('_fslog.txt', '')
    fit = None
    for l in open(log, encoding='utf-8', errors='replace'):
        if 'Wiper arms fitted to the game' in l:
            degs = [int(x) for x in re.findall(r'stroke seen (\d+) deg', l)]
            fit = ('EARLY' if 'first degrees' in l else 'whole', min(degs), max(degs))
            break
    c = glob.glob(os.path.join(d, f'*_{key}_{suffix}.csv'))
    back, breaks, first = faults(c[0]) if c else (0, [], None)
    total_back += back
    all_breaks += breaks
    if first is not None:
        firsts.append(first)
    if fit:
        (earlies if fit[0] == 'EARLY' else wholes).append(fit)
    print(f"{key:36s} first arms {fit}  first sweep {first if first is None else round(first, 1)} deg  against the stroke {back}  breaks {len(breaks)}" + (f" (largest {max(breaks):.4f} rad)" if breaks else ''))
print(f'\n{len(logs)} trucks; early first arms on {len(earlies)}' + (f' ({min(e[1] for e in earlies)}..{max(e[2] for e in earlies)} deg seen)' if earlies else '') +
      f'; whole first arms on {len(wholes)}' + (f' ({min(e[1] for e in wholes)}..{max(e[2] for e in wholes)} deg seen)' if wholes else ''))
if firsts:
    print(f'first sweep fed: {min(firsts):.1f}..{max(firsts):.1f} deg (arm 0)')
print(f'sweeps against the stroke: {total_back}; breaks: {len(all_breaks)}' + (f', largest {max(all_breaks):.4f} rad, over 0.02 rad: {sum(1 for b in all_breaks if b > 0.02)}' if all_breaks else ''))
