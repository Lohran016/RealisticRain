#!/usr/bin/env python3
"""Builds trucks.tsv, the truck list of the per-truck validation suite (trucks_matrix.ps1), from the game's own data.

Inputs (read from the game's .scs archives, read-only, by the truck-switch research):
  glass_per_cabin.tsv  one row per (model, cabin) pair that has a ready truck configuration: the front glass pane and
                       its wipers (bone:length) as the game defines them, and the /def/vehicle/... configuration file
  truck_configs.tsv    every ready configuration (model, cabin, interior, chassis, file): used to cross-check the
                       configuration files and to look for a right-hand-drive configuration

Output columns: key, model, cabin, config_file, expected_arms (front wiper bones), blade_len_ref (mean bone length, m),
front_size_ref (front pane width x height, m), tier, then group (wiper/glass group number) and wiper_model.

Tiers (plan step 12):
  T1  the three smoke trucks (DAF XF Euro6 superspace, DAF 2021 XF, Scania S 2016 highline)
  T2  one truck for each other (model, wiper model, front glass, blades) group: T1 + T2 cover every group once
  T3  every other pair (all pairs together)

Usage:
  python -I tools/truck_matrix/make_trucks.py <glass_per_cabin.tsv> <truck_configs.tsv> [-o tools/truck_matrix/trucks.tsv]
"""
from __future__ import annotations

import argparse
import csv
import re
import sys
from pathlib import Path

# Plan step 12: the smoke trucks, in the order they run.
T1 = [("daf.xf_euro6", "superspace"), ("daf.2021", "xf"), ("scania.s_2016", "highline")]

COLUMNS = ["key", "model", "cabin", "config_file", "expected_arms", "blade_len_ref", "front_size_ref", "tier", "group",
           "wiper_model"]

# A right-hand-drive configuration would show up in a cabin, interior, chassis or file name (none in 1.61's data).
RHD = re.compile(r"(^|[_./])(rhd|uk)([_./]|$)", re.IGNORECASE)


def read_tsv(path: Path) -> list[dict]:
    with path.open(encoding="utf-8", newline="") as f:
        return list(csv.DictReader(f, delimiter="\t"))


def strip_sii(name: str) -> str:
    return name[:-4] if name.endswith(".sii") else name


def blades(spec: str) -> list[tuple[str, float]]:
    """'wiper1b:0.54 wiper2b:0.54' -> [('wiper1b', 0.54), ('wiper2b', 0.54)]"""
    out = []
    for item in spec.split():
        bone, _, length = item.rpartition(":")
        out.append((bone, float(length)))
    return out


def front_size(spec: str) -> tuple[float, float]:
    w, h = spec.split(",")
    return float(w), float(h)


def fmt(x: float) -> str:
    return f"{x:.3f}".rstrip("0").rstrip(".")


def preference(config_file: str) -> int:
    """Lower is preferred as a group's representative: a plain company truck, then any company truck, then the rest."""
    if config_file.startswith("/def/vehicle/truck_company/") and config_file.count("/") == 4:
        return 0
    if config_file.startswith("/def/vehicle/truck_company/"):
        return 1
    return 2


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("glass_per_cabin", type=Path)
    ap.add_argument("truck_configs", type=Path)
    ap.add_argument("-o", "--out", type=Path, default=Path(__file__).with_name("trucks.tsv"))
    args = ap.parse_args()

    pairs = read_tsv(args.glass_per_cabin)
    configs = read_tsv(args.truck_configs)

    rows = []
    for p in pairs:
        model, cabin = p["truck"], strip_sii(p["cabin"])
        bl = blades(p["front_wipers(bone:length)"])
        w, h = front_size(p["front_size_m"])
        rows.append({
            "key": f"{model}_{cabin}".replace(".", "_"),
            "model": model,
            "cabin": cabin,
            "config_file": p["config_file"],
            "expected_arms": len(bl),
            "blade_len_ref": fmt(sum(length for _, length in bl) / len(bl)) if bl else "",
            "front_size_ref": f"{w:g}x{h:g}",
            "wiper_model": p["wiper_model"],
            # Group: same model, wiper model, front glass and blades (numbers compared as numbers: 2.50 == 2.5).
            "_group": (model, p["wiper_model"], (w, h), tuple(length for _, length in bl)),
        })

    keys = [r["key"] for r in rows]
    dupes = sorted({k for k in keys if keys.count(k) > 1})
    if dupes:
        print("duplicate keys:", ", ".join(dupes), file=sys.stderr)
        return 1

    # Group numbers in first-seen order; each group's representative is its T1 truck, else the preferred file.
    groups: dict[tuple, list[dict]] = {}
    for r in rows:
        groups.setdefault(r["_group"], []).append(r)
    t1_keys = {f"{m}_{c}".replace(".", "_") for m, c in T1}
    missing_t1 = t1_keys - set(keys)
    if missing_t1:
        print("T1 trucks missing from the input:", ", ".join(sorted(missing_t1)), file=sys.stderr)
        return 1
    for n, members in enumerate(groups.values(), start=1):
        for r in members:
            r["group"] = n
        rep = next((r for r in members if r["key"] in t1_keys), None)
        if rep is None:
            rep = min(members, key=lambda r: (preference(r["config_file"]), members.index(r)))
        for r in members:
            r["tier"] = "T1" if r["key"] in t1_keys else ("T2" if r is rep else "T3")

    t1_order = {f"{m}_{c}".replace(".", "_"): i for i, (m, c) in enumerate(T1)}
    rows.sort(key=lambda r: (r["tier"], t1_order.get(r["key"], 0), r["model"], r["cabin"]))

    args.out.parent.mkdir(parents=True, exist_ok=True)
    with args.out.open("w", encoding="utf-8", newline="") as f:
        wr = csv.writer(f, delimiter="\t", lineterminator="\n")
        wr.writerow(COLUMNS)
        for r in rows:
            wr.writerow([r[c] for c in COLUMNS])

    # Cross-checks, printed only: the configuration file must be one of the ready configurations of the same pair.
    known = {(c["truck"], strip_sii(c["cabin"]), c["file"]) for c in configs}
    files = {c["file"] for c in configs}
    for r in rows:
        if (r["model"], r["cabin"], r["config_file"]) not in known:
            where = "listed for another pair" if r["config_file"] in files else "not in truck_configs.tsv"
            print(f"warning: {r['key']}: {r['config_file']} {where}")

    rhd = [c for c in configs if any(RHD.search(c.get(k, "")) for k in ("cabin", "interior", "chassis", "file"))]
    tiers = {t: sum(1 for r in rows if r["tier"] == t) for t in ("T1", "T2", "T3")}
    print(f"{args.out}: {len(rows)} trucks, {len(groups)} wiper/glass groups; "
          f"T1 {tiers['T1']}, T2 {tiers['T2']} (T1+T2 {tiers['T1'] + tiers['T2']}), T3 {tiers['T3']}")
    print("expected arms:", ", ".join(f"{n} arms x{sum(1 for r in rows if r['expected_arms'] == n)}"
                                      for n in sorted({r['expected_arms'] for r in rows})))
    if rhd:
        print("right-hand-drive configurations:")
        for c in rhd:
            print(f"  {c['truck']} {c['cabin']} {c['file']}")
    else:
        print(f"right-hand-drive configurations: none among the {len(configs)} configurations "
              "(the stroke across +-180 deg stays covered by the unit test only)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
