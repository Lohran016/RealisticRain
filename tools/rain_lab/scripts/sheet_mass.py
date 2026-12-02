"""Water balance of the sheet from rain_lab's timeline.csv (the ledger columns, see RuntimeStats and shaders/sheet.hlsl).

Every row of timeline.csv holds one reading of the windshield sheet's ledger: the state of a frame a few frames old (the water in
the sheet) and the flows summed since the start (cumulative, mL), all from that one frame. So at every row

    residual = deposited - (in the sheet + out + to film + beads + shed + wiped - absorbed)

must be 0: the water laid on the sheet is in it, or went over the glass edge, to the film, into beads or shed drops, or under a
blade; the water taken from drops (absorbed) came in on top of what was laid. A residual above 0 is water that vanished, below 0
water the solver made. The solver's own clamp (sheet_clamped_ml, water made out of nothing by a max(.., 0)) is reported apart:
it must be 0, and it is one reason for a negative residual.

What a blade wipes goes into its load (shaders/sheet.hlsl CSSheetWipeEmit) and from there into its bow wave's drops, or back into
the sheet ahead of the blade (through the source, which the next frame lays), or it waits in the load; while the sheet runs the
load also takes back what the blades' carried drops spilled (sheet_wipe_spill_in_ml: water from the drops, an inflow like
"absorbed"). When the file has those columns, the balance takes the water's place instead of "wiped": the bow wave's drops
(sheet_wipe_emitted_ml) left, what waits in the blades' load (sheet_wipe_held_ml) and what is on its way back to the sheet
(sheet_wipe_riding_ml, the reading frame's ride) are still there - the ride laid by then is in the sheet. The blades' own balance

    wipe residual = wiped + wipe spill in - (wipe emitted + wipe returned + wipe held)

is reported apart: whole nanolitres on every side, it must be exactly 0 (to the CSV's 1e-6 mL).

Columns used: sheet_volume_ml, sheet_out_ml, sheet_to_film_ml, sheet_bead_ml, sheet_shed_ml, sheet_wiped_ml, sheet_absorbed_ml,
sheet_deposit_ml, sheet_clamped_ml, sheet_ledger_lost, sheet_wipe_emitted_ml, sheet_wipe_held_ml, sheet_wipe_returned_ml,
sheet_wipe_riding_ml. A column the file does not have, or one that is 0 on every row, counts as 0: the words the kernel fills so far
work as they are, the rest join as the kernel fills them (the report lists the flows that stayed 0 all run, so that a 0 is not
mistaken for a balance).

Not in the ledger, so they show up as a positive residual: frames whose ledger was not read back in time (sheet_ledger_lost). (When
the solver stops, its events pass hands what is left to the film: booked as to film.)

The ledger books whole nanolitres, each pass's group sums rounded up or down at random with the fraction as the odds: the totals are
exact on average, and a row carries a rounding noise of some nL (at most about half the square root of the groups that held water,
per word and frame). On the first rows of a light deposit, with a microlitre laid, that is over 0.5 %: --floor-ul sets the noise
floor under which a residual counts as balanced (default 0.05 uL).

Usage:  python -I sheet_mass.py [--tol PERCENT] [--floor-ul UL] [--rows] [--after SECONDS] <timeline.csv | scenario dir | run dir>...

A folder is searched for timeline.csv files (run_matrix.ps1's layout works as it is). Per file: the deposited water at the end,
the last residual (mL and % of deposited), the worst residual over the rows with at least 0.001 mL deposited, the clamp, the lost
frames; with the bow wave's columns, the water wiped, emitted as drops and held at the end and the worst |wipe residual|. --rows
prints every row's residual. --after ignores the rows before that time (s). Exit code 1 when a worst |residual| is above --tol
percent of the deposited water (default 0.5) and above the floor, when a wipe residual is over 1e-5 mL, or when no file with
deposits was read.
"""
import argparse
import csv
import os
import sys

FLOWS_OUT = ["sheet_out_ml", "sheet_to_film_ml", "sheet_bead_ml", "sheet_shed_ml", "sheet_wiped_ml"]
FLOWS_IN = ["sheet_absorbed_ml", "sheet_wipe_spill_in_ml"]
# With the bow wave's columns, the blades' water is where it went from their load: its drops (a flow) and the load (the state), and
# (when the file has it) the ride on its way back to the sheet (the state; what rode on before is in the sheet's volume).
WIPE_PARTS = ["sheet_wipe_emitted_ml", "sheet_wipe_held_ml"]
WIPE_RIDING = "sheet_wipe_riding_ml"
WIPE_RETURNED = "sheet_wipe_returned_ml"
WIPE_TOL_ML = 1e-5  # the CSV prints 1e-6 mL: four columns' rounding


def find_timelines(paths):
    found = []
    for p in paths:
        if os.path.isfile(p):
            found.append(p)
        elif os.path.isdir(p):
            for root, _dirs, files in os.walk(p):
                if "timeline.csv" in files:
                    found.append(os.path.join(root, "timeline.csv"))
        else:
            print(f"{p}: not found")
    return sorted(found)


def num(row, key):
    try:
        return float(row.get(key) or 0.0)
    except ValueError:
        return 0.0


def analyse(path, after, show_rows, floor_ml=0.0):
    with open(path, newline="") as f:
        rows = list(csv.DictReader(f))
    rows = [r for r in rows if num(r, "time_s") >= after]
    if not rows or "sheet_deposit_ml" not in rows[0]:
        return None
    bow = all(k in rows[0] for k in WIPE_PARTS)
    outs = [k for k in FLOWS_OUT if not (bow and k == "sheet_wiped_ml")] + (WIPE_PARTS + [WIPE_RIDING] if bow else [])
    res, wipe_res = [], []
    for r in rows:
        deposited = num(r, "sheet_deposit_ml")
        accounted = num(r, "sheet_volume_ml") + sum(num(r, k) for k in outs) - sum(num(r, k) for k in FLOWS_IN)
        res.append((num(r, "time_s"), deposited, deposited - accounted))
        if bow:
            wipe_res.append((num(r, "time_s"), num(r, "sheet_wiped_ml") + num(r, "sheet_wipe_spill_in_ml") - sum(num(r, k) for k in WIPE_PARTS)
                             - num(r, WIPE_RETURNED)))
    if show_rows:
        for (t, dep, rs), wr in zip(res, wipe_res or [None] * len(res)):
            print(f"  {t:8.2f} s  deposited {dep:10.5f} mL  residual {rs:+10.5f} mL" + (f"  ({100.0 * rs / dep:+.3f} %)" if dep > 0 else "")
                  + (f"  wipe residual {wr[1]:+.6f} mL" if wr else ""))
    last_t, last_dep, last_rs = res[-1]
    seen = [(t, d, r) for t, d, r in res if d >= 1e-3]
    worst = max(seen, key=lambda x: abs(x[2]) / x[1]) if seen else None
    # The worst row above the rounding floor (None when every row is within it).
    over = [(t, d, r) for t, d, r in seen if abs(r) > floor_ml]
    worst_over = max(over, key=lambda x: abs(x[2]) / x[1]) if over else None
    unfilled = [k for k in FLOWS_OUT + FLOWS_IN if all(num(r, k) == 0.0 for r in rows)]
    last = rows[-1]
    return {
        "path": path,
        "deposited": last_dep,
        "last_res": last_rs,
        "last_rel": 100.0 * last_rs / last_dep if last_dep > 0 else None,
        "worst": worst,
        "worst_rel": 100.0 * abs(worst[2]) / worst[1] if worst else None,
        "worst_over_rel": 100.0 * abs(worst_over[2]) / worst_over[1] if worst_over else None,
        "clamped": max(num(r, "sheet_clamped_ml") for r in rows),
        "lost": max(num(r, "sheet_ledger_lost") for r in rows),
        "unfilled": unfilled,
        "peak": max(num(r, "sheet_volume_ml") for r in rows),
        "bow": bow,
        "wiped": num(last, "sheet_wiped_ml"),
        "emitted": num(last, "sheet_wipe_emitted_ml"),
        "held": num(last, "sheet_wipe_held_ml"),
        "returned": num(last, WIPE_RETURNED),
        "spill_in": num(last, "sheet_wipe_spill_in_ml"),
        "wipe_worst": max((abs(w) for _t, w in wipe_res), default=0.0),
    }


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("paths", nargs="+")
    ap.add_argument("--tol", type=float, default=0.5, help="largest |residual| as a percentage of the deposited water")
    ap.add_argument("--floor-ul", type=float, default=0.05, help="|residual| under this (uL) is the ledger's rounding noise")
    ap.add_argument("--rows", action="store_true", help="print every row's residual")
    ap.add_argument("--after", type=float, default=0.0, help="ignore rows before this time (s)")
    a = ap.parse_args()
    files = find_timelines(a.paths)
    bad = False
    read = 0
    for path in files:
        if a.rows:
            print(path)
        r = analyse(path, a.after, a.rows, a.floor_ul * 1e-3)
        if r is None:
            print(f"{path}: no ledger columns or no rows")
            continue
        if r["deposited"] <= 0:
            print(f"{path}: nothing deposited on the sheet")
            continue
        read += 1
        wt, wd, wr = r["worst"]
        print(f"{path}\n  deposited {r['deposited']:.4f} mL, peak in the sheet {r['peak']:.4f} mL; last residual {r['last_res']:+.5f} mL "
              f"({r['last_rel']:+.3f} %); worst {100.0 * wr / wd:+.3f} % at {wt:.1f} s ({wr * 1e3:+.4f} uL; over the rounding floor "
              + (f"{r['worst_over_rel']:.3f} %" if r["worst_over_rel"] is not None else "none") + f"); clamped {r['clamped']:.5f} mL; lost frames {r['lost']:.0f}"
              + (f"; flows 0 all run: {', '.join(k[6:-3] for k in r['unfilled'])}" if r["unfilled"] else ""))
        if r["bow"]:
            print(f"  blades: wiped {r['wiped']:.5f} mL + drops' spill taken back {r['spill_in']:.5f} mL = bow-wave drops {r['emitted']:.5f} mL + "
                  f"rode on in the sheet {r['returned']:.5f} mL + held {r['held']:.5f} mL; worst |wipe residual| {r['wipe_worst'] * 1e3:.4f} uL")
            if r["wipe_worst"] > WIPE_TOL_ML:
                bad = True
        if r["worst_over_rel"] is not None and r["worst_over_rel"] > a.tol:
            bad = True
    if read == 0:
        print("no timeline with deposits read")
        return 1
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
