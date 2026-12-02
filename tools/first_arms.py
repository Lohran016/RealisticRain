# Per truck log of a wipburst run: the arm fits in order (time, early or not, samples, stroke seen), and from the angle CSV how
# far the blade had got when its first sweep was fed.
import sys, re, glob, os, csv, math
for d in sys.argv[1:]:
    for log in sorted(glob.glob(os.path.join(d, '*_wblog.txt')) + glob.glob(os.path.join(d, '*_fslog.txt'))):
        key = os.path.basename(log).split('_', 1)[1].replace('_wblog.txt', '').replace('_fslog.txt', '')
        fits = []
        for l in open(log, encoding='utf-8', errors='replace'):
            if 'Wiper arms fitted to the game' in l:
                early = 'first degrees' in l
                parts = re.findall(r'lane (\d): (\d+) samples.*?stroke seen (\d+) deg', l)
                fits.append((l[11:23], early, [(int(a), int(b), int(c)) for a, b, c in parts]))
        print('==', os.path.basename(d), key, '-', len(fits), 'fits')
        for t, early, parts in fits[:6]:
            print('   ', t, 'EARLY' if early else 'whole', ' '.join(f'lane{a}: {b} samples, {c} deg' for a, b, c in parts))
        c = glob.glob(os.path.join(d, f'*_{key}_wb1.csv')) + glob.glob(os.path.join(d, f'*_{key}_fs.csv'))
        if not c: continue
        rows = [r for r in csv.DictReader(open(c[0], newline='')) if r['arm'] == '0']
        fed = [i for i, r in enumerate(rows) if int(r['fed']) & 1]
        if not fed: print('    never fed'); continue
        # the first fed row whose blade is off park, and the sweep it made
        for i in fed:
            r = rows[i]
            if abs(float(r['sweep_end']) - float(r['sweep_from'])) > 0.01 or abs(float(r['turn'])) > 1e-4:
                lo, hi = float(r['stroke_lo']), float(r['stroke_hi'])
                print(f"    arm 0 first sweep at {r['time']} s: from {math.degrees(float(r['sweep_from'])):.1f} to {math.degrees(float(r['sweep_end'])):.1f} deg (game blade {math.degrees(float(r['game_angle'])):.1f}; stroke in use {math.degrees(lo):.1f}..{math.degrees(hi):.1f})")
                break
