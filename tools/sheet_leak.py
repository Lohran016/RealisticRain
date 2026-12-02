"""Sheets a wiper blade went over and left, from rain_lab --dump-shots output. A sheet in the strip a moving blade swept during the
last 0.12 s, older than 0.2 s, was there before the blade passed its place and is still there.
Usage: sheet_leak.py <run dir> <fps>"""
import csv
import glob
import math
import sys

BAND_S, OLD_S = 0.12, 0.2


def past_blade(px, py, pivot, offset, blade):
    rx, ry = px - pivot[0], py - pivot[1]
    rad = max(math.hypot(rx, ry), 1e-4)
    a = math.atan2(ry, rx) - math.asin(max(-1.0, min(1.0, offset / rad))) - blade
    return a - 2 * math.pi * math.floor((a + math.pi) / (2 * math.pi))


run, fps = sys.argv[1], float(sys.argv[2])
shots = sorted(glob.glob(run + '/t*_drops.csv'))
reach = {}
for f in shots:
    for b in csv.DictReader(open(f[:-4] + '.wipers.csv')):
        lo, hi = reach.get(b['wiper'], (1e9, -1e9))
        reach[b['wiper']] = (min(lo, float(b['sweep_from']), float(b['sweep_to'])), max(hi, float(b['sweep_from']), float(b['sweep_to'])))
sheets = band = leak = moving = 0
for f in shots:
    rows = [r for r in csv.DictReader(open(f)) if float(r.get('sheet_mm', 0)) > 0.0]
    cutting = sum(1 for r in rows if float(r['star']) != 0.0)
    rows = [r for r in rows if float(r['star']) == 0.0]  # being cut along the blade: what it has passed is not drawn
    sheets += len(rows)
    for b in csv.DictReader(open(f[:-4] + '.wipers.csv')):
        if float(b['enabled']) < 0.5:
            continue
        turn = float(b['turn'])
        omega = turn * fps
        if abs(omega) < 0.8:
            continue
        moving += 1
        stroke = 1.0 if omega > 0 else -1.0
        cur = float(b['sweep_to'])
        pivot = (float(b['pivot_u']), float(b['pivot_v']))
        tip, inner, off = float(b['tip_radius']), float(b['inner_radius']), float(b['offset'])
        lo, hi = reach[b['wiper']]
        swept = (cur - lo) if stroke > 0 else (hi - cur)
        for d in rows:
            x, y = float(d['u']), float(d['v'])
            rad = math.hypot(x - pivot[0], y - pivot[1])
            if rad < inner + 0.02 or rad > tip - 0.02 or rad <= abs(off):
                continue
            behind = -past_blade(x, y, pivot, off, cur) * stroke
            if behind <= 0.02 / rad or behind > min(abs(omega) * BAND_S, swept):
                continue
            band += 1
            if float(d['age_s']) > OLD_S:
                leak += 1
print(f'{len(shots)} shots, {sheets} sheets, {moving} moving blades: {band} sheets in the strip just swept, {leak} of them older than the pass')
