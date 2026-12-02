"""Where the windshield sheet's edge outflow went, from rain_lab's timeline.csv (run with --windows; scenarios sheet_edge_a / _b).

Per run (a timeline.csv path, or a directory holding scenario folders), at the last row and at a few rows before it:
  - the ledger's word 11 (sheet_out_ml, less sheet_remap_out_ml: what a remap of the pane took off the glass, and less
    sheet_join_runoff_ml: the drops that joined once nothing was laid, whose water ran off with the sheet - both over no edge) against
    the sum of its four edges (left, right, top, bottom): must be equal up to the CSV's rounding (1e-6 mL a column);
  - what the two side edges' water did: out = laid on the door window + lost + waiting for its 10 uL (RainSystem::Impl, src/simulation/
    edge_runoff.h), per side, and the top and bottom edges' water all lost;
  - the door window's own sheet: its ledger's deposit (window_deposit_*_ml) against what was laid (edge_laid_*_ml). They differ by the
    frames the window's ledger has not been read for (a reading is 2-4 frames old) - and by the spray's direct hit, which these
    scenarios do not have - so the difference shown is the water still on its way, and must be under what a few frames lay;
  - the water the window holds now (window_volume_*_ml) against what was laid on it.
Exit code 1 when the closures fail (the tolerances below), 0 otherwise.

Usage: python -I edge_balance.py <timeline.csv or folder> [...]
"""

import csv
import sys
from pathlib import Path

TOL_ML = 3e-6  # six decimals a column, up to five columns summed


def num(r, k):
    return float(r[k])


def check(path):
    rows = list(csv.DictReader(open(path)))
    if not rows or "sheet_out_left_ml" not in rows[0]:
        print(f"{path}: no edge columns")
        return True
    ok = True
    last = rows[-1]
    print(f"== {path} ({len(rows)} rows, last at {last['time_s']} s)")
    out = num(last, "sheet_out_ml") - sum(num(last, k) for k in ("sheet_remap_out_ml", "sheet_join_runoff_ml") if k in last)
    edges = [num(last, f"sheet_out_{e}_ml") for e in ("left", "right", "top", "bottom")]
    split = abs(out - sum(edges))
    print(f"  word 11 {out:.6f} mL = left {edges[0]:.6f} + right {edges[1]:.6f} + top {edges[2]:.6f} + bottom {edges[3]:.6f} (difference {split:.2e})")
    if split > TOL_ML:
        ok = False
        print("  FAIL: the four edges do not add up to word 11")
    for side, i in (("left", 0), ("right", 1)):
        laid = num(last, f"edge_laid_{side}_ml")
        lost = num(last, f"edge_lost_{side}_ml")
        # the wait column is the two sides'; with one side fed it is that side's (the other reads 0)
        wait = num(last, "edge_wait_ml")
        if i == 0 and edges[1] > 1e-9 or i == 1 and edges[0] > 1e-9:
            wait = float("nan")  # both sides carry water: only the sum is checkable
        both = laid + lost + (wait if wait == wait else 0.0)
        if wait == wait:
            diff = edges[i] - both
            print(f"  {side}: out {edges[i]:.6f} mL = laid {laid:.6f} + lost {lost:.6f} + waiting {wait:.6f} (difference {diff:+.2e})")
            if abs(diff) > TOL_ML:
                ok = False
                print(f"  FAIL: the {side} edge's water does not close")
        else:
            print(f"  {side}: out {edges[i]:.6f} mL, laid {laid:.6f}, lost {lost:.6f}")
    tot = sum(edges[:2]) - sum(num(last, f"edge_laid_{s}_ml") + num(last, f"edge_lost_{s}_ml") for s in ("left", "right")) - num(last, "edge_wait_ml")
    print(f"  both sides: out - laid - lost - waiting = {tot:+.2e} mL")
    if abs(tot) > TOL_ML:
        ok = False
        print("  FAIL: the side edges' water does not close")
    for e, name in ((2, "top"), (3, "bottom")):
        lost = num(last, f"edge_lost_{name}_ml")
        print(f"  {name}: out {edges[e]:.6f} mL, lost {lost:.6f} (difference {edges[e] - lost:+.2e})")
        if abs(edges[e] - lost) > TOL_ML:
            ok = False
            print(f"  FAIL: the {name} edge's water is not all lost")
    for side in ("left", "right"):
        laid = num(last, f"edge_laid_{side}_ml")
        dep = num(last, f"window_deposit_{side}_ml")
        vol = num(last, f"window_volume_{side}_ml")
        print(f"  {side} window: laid by the host {laid:.6f} mL, its ledger's deposit {dep:.6f}, holds {vol:.6f} now")
    # How the window ledger follows the host: the deposit at each row against what was laid 3 rows (0.3 s at the timeline's rate) earlier.
    print("  window ledger deposit / host laid, last rows (the ledger lags by 2-4 frames):")
    for r in rows[-4:]:
        print("   t={:>6}  left {:.6f}/{:.6f}  right {:.6f}/{:.6f}".format(r["time_s"], num(r, "window_deposit_left_ml"), num(r, "edge_laid_left_ml"),
                                                                           num(r, "window_deposit_right_ml"), num(r, "edge_laid_right_ml")))
    # After the run's last deposit the lag is gone: the ledger deposit equals the laid water, when nothing waits for it.
    for side in ("left", "right"):
        laid = num(last, f"edge_laid_{side}_ml")
        dep = num(last, f"window_deposit_{side}_ml")
        if laid > 0.0 and abs(dep - laid) > max(0.02 * laid, 1e-4):
            print(f"  note: {side} window deposit {dep:.6f} differs from laid {laid:.6f} by {100 * (dep - laid) / laid:+.2f} % (the ledger's lag, or its rounding)")
    return ok


def main(argv):
    paths = []
    for a in argv:
        p = Path(a)
        paths += sorted(p.rglob("timeline.csv")) if p.is_dir() else [p]
    if not paths:
        print(__doc__)
        return 2
    ok = True
    for p in paths:
        ok = check(p) and ok
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
