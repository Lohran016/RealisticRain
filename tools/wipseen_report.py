"""Where the blade SEEN in the picture lies from the game's blade and from the wipe, per arm, per direction and along the stroke.

    python -I tools/wipseen_report.py <folder with *_fast.csv / *_slow.csv of `dump_wiper_angles`> [--bins 4]

Each CSV row is one arm in one read-back of the tracker's state (RainSystem::DumpWiperAngles):
    time,arm,fed,angle,tracked,sweep_from,sweep_end,game_angle,game_end,seen_ahead,rate,turn,drawn_shift,stroke_lo,stroke_hi,...
`seen_ahead` is how far the blade seen in the depth lies AHEAD of the game's blade along its motion (rad; 9 = not seen); `turn` the
game blade's turn in that frame; `sweep_end - game_angle` what the sweep added to the game's angle (its lead and its move onto the
drawn blade). `neighbour` (dumps since 2026-11-15 evening): 1 where the blade read was ANOTHER arm's (wipers that turn against each
other park side by side - the coaches; sim::SeenOnNeighbourBlade): those rows are left out here, as the plugin leaves them out, and
counted. Dumps without the column (session e381 and before) hold such rows as if they were the arm's own blade: on the coaches the
parts of the stroke next to park read several degrees off there, which is the other blade, not an error of the wipe.

Per arm and per part of the stroke (0 = the low end of the stroke's angles):
    seen-game up / down   the seen blade minus the game's, as an angle (deg), on strokes turning up and down
    space                 their mean: the offset FIXED IN SPACE there (parallax of glass off the pane's plane, the arm beside the blade)
    along                 half their difference, along the motion (negative: the seen blade behind) - a lag
    moved                 what the sweep was moved in space (mean over both directions of sweep_end - game_angle: a lead cancels)
    left                  space - moved: how far the wipe still lies from the seen blade, in degrees and in mm at the blade's tip
"""
import argparse
import csv
import glob
import math
import os
import sys


def wrap(a):
    return a - 2.0 * math.pi * math.floor((a + math.pi) / (2.0 * math.pi))


def mean(v):
    return sum(v) / len(v) if v else float('nan')


def report(path, bins, tip):
    rows = list(csv.DictReader(open(path, newline='')))
    arms = sorted({int(r['arm']) for r in rows})
    out = []
    for a in arms:
        mine = [r for r in rows if int(r['arm']) == a and int(float(r['fed'])) == 1]
        ok = []
        other = 0
        for r in mine:
            if r.get('neighbour') == '1':
                other += 1
                continue
            ahead, turn = float(r['seen_ahead']), float(r['turn'])
            lo, hi = float(r['stroke_lo']), float(r['stroke_hi'])
            if abs(ahead) >= 0.5 or abs(turn) <= 1e-5 or hi <= lo + 0.1:
                continue
            game = float(r['game_angle'])
            mid = 0.5 * (lo + hi)
            f = (mid + wrap(game - mid) - lo) / (hi - lo)
            ok.append((min(bins - 1, max(0, int(f * bins))), 1 if turn > 0 else -1, ahead, wrap(float(r['sweep_end']) - game), abs(turn)))
        if len(ok) < 40:
            out.append('  a%d: %d usable rows of %d' % (a, len(ok), len(mine)))
            continue
        step = mean([t[4] for t in ok]) * 57.29578
        line = '  a%d (%d rows, step %.2f deg%s):' % (a, len(ok), step, ', %d more were the other blade' % other if other else '')
        worst = 0.0
        for b in range(bins):
            up = [t for t in ok if t[0] == b and t[1] > 0]
            dn = [t for t in ok if t[0] == b and t[1] < 0]
            if len(up) < 5 or len(dn) < 5:
                line += '\n     part %d: up %d rows, down %d rows - too few' % (b, len(up), len(dn))
                continue
            su, sd = mean([t[2] for t in up]) * 57.29578, -mean([t[2] for t in dn]) * 57.29578  # seen - game as an angle
            space, along = 0.5 * (su + sd), 0.5 * (su - sd)
            moved = 0.5 * (mean([t[3] for t in up]) + mean([t[3] for t in dn])) * 57.29578
            left = space - moved
            worst = max(worst, abs(left))
            line += ('\n     part %d: seen-game up %+.2f down %+.2f | space %+.2f along %+.2f | moved %+.2f | left %+.2f deg (%.0f mm at the tip)'
                     % (b, su, sd, space, along, moved, left, abs(left) / 57.29578 * tip * 1000.0))
        line += '\n     worst left %.2f deg (%.0f mm at the tip)' % (worst, worst / 57.29578 * tip * 1000.0)
        out.append(line)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('folder')
    ap.add_argument('--bins', type=int, default=4)
    ap.add_argument('--tip', type=float, default=0.9, help='the blade tip\'s radius from the pivot, m (for the mm figure)')
    args = ap.parse_args()
    files = sorted(glob.glob(os.path.join(args.folder, '*_fast.csv')) + glob.glob(os.path.join(args.folder, '*_slow.csv')))
    if not files:
        print('no *_fast.csv / *_slow.csv in', args.folder)
        return 1
    for f in files:
        print(os.path.basename(f))
        for line in report(f, args.bins, args.tip):
            print(line)
    return 0


if __name__ == '__main__':
    sys.exit(main())
