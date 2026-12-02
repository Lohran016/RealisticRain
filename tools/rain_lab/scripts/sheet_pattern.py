"""Pattern of the water sheet from rain_lab's --dump-sheet files: wet share, rivulets along rows, drops against a control.

rain_lab --dump-sheet writes, at every shot, <shot>_sheet.raw (the windshield sheet's depth in mm, float32, row-major, row 0 the
top of the glass) and <shot>_sheet.json (width, height, texel size in m, time). This script reads them back.

Per dump:
  wet share      the share of cells at least --wet-um deep (default 25 um, the solver's wet depth) and the sheet's greatest depth;
  rivulets       at each row --rows-cm below the top of the glass (default 23, 31 and 39 cm): the number of separate wet runs
                 along the row, the spacing (glass width / runs, cm), the mean run width (mm) and the mean depth in the runs (mm),
                 as the prototype's spacing.py reports them;
  drops          with --control: the drops alive at the dump's time in the run's timeline.csv (found next to the dump, or given by
                 --timeline) against the control's timeline.csv at the same time, and their ratio (the safety patch's limit is 2).

Usage:  python -I sheet_pattern.py [--wet-um UM] [--rows-cm A,B,C] [--timeline CSV] [--control CSV] <dump.json | dump.raw | folder>...

A folder is searched for *_sheet.json. Exit code 0; the numbers are for reading, the limits are the caller's.
"""
import argparse
import csv
import json
import os
import sys

import numpy as np


def find_dumps(paths):
    found = []
    for p in paths:
        if os.path.isdir(p):
            for root, _dirs, files in os.walk(p):
                found += [os.path.join(root, f) for f in files if f.endswith("_sheet.json")]
        elif p.endswith(".raw"):
            found.append(p[:-4] + ".json")
        elif os.path.isfile(p):
            found.append(p)
        else:
            print(f"{p}: not found")
    return sorted(found)


def load(json_path):
    with open(json_path) as f:
        head = json.load(f)
    raw = os.path.join(os.path.dirname(json_path), head.get("file", os.path.basename(json_path)[:-5] + ".raw"))
    depth = np.fromfile(raw, dtype="<f4")
    depth = depth.reshape(head["height"], head["width"])
    return head, depth


def rivulets(wet, depth, row, texel_x):
    """Runs of wet cells along one row: count, spacing (m), mean width (m), mean depth (mm)."""
    line = wet[row]
    runs = int(np.sum(line[1:] & ~line[:-1])) + int(line[0])
    widths, cur = [], 0
    for v in line:
        if v:
            cur += 1
        elif cur:
            widths.append(cur)
            cur = 0
    if cur:
        widths.append(cur)
    span = len(line) * texel_x
    spacing = span / runs if runs else float("nan")
    mean_w = float(np.mean(widths)) * texel_x if widths else 0.0
    mean_h = float(depth[row][line].mean()) if line.any() else 0.0
    return runs, spacing, mean_w, mean_h


def drops_at(timeline, t):
    """Active drops in timeline.csv at the row nearest to time t (s), or None."""
    if not timeline or not os.path.isfile(timeline):
        return None
    best = None
    with open(timeline, newline="") as f:
        for r in csv.DictReader(f):
            try:
                dt = abs(float(r["time_s"]) - t)
                if best is None or dt < best[0]:
                    best = (dt, int(float(r["active_drops"])))
            except (KeyError, ValueError):
                continue
    return best[1] if best and best[0] < 0.2 else None


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("paths", nargs="+")
    ap.add_argument("--wet-um", type=float, default=25.0, help="depth (um) from which a cell counts as wet")
    ap.add_argument("--rows-cm", default="23,31,39", help="rows to read, in cm below the top of the glass")
    ap.add_argument("--timeline", help="the run's timeline.csv (default: the one next to the dump)")
    ap.add_argument("--control", help="timeline.csv of the control run, for the drop count")
    a = ap.parse_args()
    rows_cm = [float(x) for x in a.rows_cm.split(",") if x]
    dumps = find_dumps(a.paths)
    if not dumps:
        print("no --dump-sheet files found")
        return 1
    for jp in dumps:
        head, depth = load(jp)
        tx, ty = head["texel_x_m"], head["texel_y_m"]
        wet = depth >= a.wet_um * 1e-3
        line = f"{os.path.basename(jp)[:-11]} t={head['time_s']:.1f}s {head['width']}x{head['height']} texel {tx * 1000:.2f}x{ty * 1000:.2f} mm: " \
               f"wet share {100.0 * wet.mean():.2f} % (>= {a.wet_um:g} um), max {depth.max():.3f} mm, " \
               f"volume {float(depth.sum()) * 1e-3 * tx * ty * 1e6:.3f} mL"
        print(line)
        for cm in rows_cm:
            row = min(int(cm / 100.0 / ty), head["height"] - 1)
            n, sp, w, h = rivulets(wet, depth, row, tx)
            print(f"    {cm:4.0f} cm: {n} rivulets, spacing {sp * 100:.1f} cm, width {w * 1000:.1f} mm, depth in them {h:.3f} mm")
        timeline = a.timeline or os.path.join(os.path.dirname(jp), "timeline.csv")
        mine = drops_at(timeline, head["time_s"])
        if a.control:
            ctrl = drops_at(a.control, head["time_s"])
            if mine is not None and ctrl is not None:
                print(f"    drops {mine} against {ctrl} in the control" + (f": x{mine / ctrl:.2f}" if ctrl > 0 else ""))
            else:
                print("    drops: no row near this time in the timeline or the control")
        elif mine is not None:
            print(f"    drops {mine}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
