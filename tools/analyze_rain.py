#!/usr/bin/env python3
"""Measures the rain on the glass, frame by frame, from a recording of the game or of rain_lab.

Input: a directory of PNG frames (the in-game harness: `record <name> <seconds> <fps>` writes <name>_NNNN.png into
RealisticRainCaptures; rain_lab --dump-shots writes tNNN.N.png) or a video file. The frames should be captured with a
water-only debug view (Debug.View=Height for the drops, Debug.View=Film for trails and film), where the background
plays no part: every bright pixel is water. Normal frames work for the temporal-stability metric.

Metrics (per frame pair, then summarised):
  coverage        share of the analysed area that is wet (above --threshold)
  drops           connected wet blobs larger than --min-area pixels, and their mean equivalent diameter (px)
  flow            dense optical flow (Farneback) of the water between frames: mean direction of motion (degrees,
                  0 = right, 90 = up on screen), mean speed of the moving water (px/s) and the moving share
  persistence     correlation of the wet map with the one --lag seconds earlier (trails that stay: close to 1)
  drying          time for the wet coverage to fall to 1/e of its value at --dry-start seconds (rain stopped)
  flicker         mean absolute change of pixels that do not move (temporal stability; noise shows up here)

Usage:
  python tools/analyze_rain.py <frames dir | video> [--fps 10] [--mask mask.png] [--out report_dir]

Requires numpy and OpenCV (pip install numpy opencv-python-headless).
"""
from __future__ import annotations

import argparse
import csv
import json
import math
import sys
from pathlib import Path

try:
    import numpy as np
    import cv2
except ImportError as e:  # pragma: no cover - environment check
    sys.exit(f"analyze_rain.py needs numpy and OpenCV: pip install numpy opencv-python-headless ({e})")


def load_frames(source: Path, fps: float):
    """Yields (time_s, grey float32 image 0..1) in order."""
    if source.is_dir():
        files = sorted(p for p in source.iterdir() if p.suffix.lower() == ".png")
        if not files:
            sys.exit(f"no PNG frames in {source}")
        for i, f in enumerate(files):
            img = cv2.imread(str(f), cv2.IMREAD_GRAYSCALE)
            if img is None:
                continue
            yield i / fps, img.astype(np.float32) / 255.0
        return
    cap = cv2.VideoCapture(str(source))
    if not cap.isOpened():
        sys.exit(f"cannot open {source}")
    video_fps = cap.get(cv2.CAP_PROP_FPS) or fps
    i = 0
    while True:
        ok, frame = cap.read()
        if not ok:
            break
        grey = cv2.cvtColor(frame, cv2.COLOR_BGR2GRAY)
        yield i / video_fps, grey.astype(np.float32) / 255.0
        i += 1


def blob_stats(wet: np.ndarray, min_area: int):
    count, _labels, stats, _ = cv2.connectedComponentsWithStats(wet.astype(np.uint8), connectivity=8)
    areas = stats[1:, cv2.CC_STAT_AREA]
    areas = areas[areas >= min_area]
    if areas.size == 0:
        return 0, 0.0
    return int(areas.size), float(np.mean(2.0 * np.sqrt(areas / math.pi)))


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("source", type=Path, help="directory of PNG frames or a video file")
    ap.add_argument("--fps", type=float, default=10.0, help="frame rate of a PNG sequence (default 10)")
    ap.add_argument("--mask", type=Path, help="PNG, white = area to analyse (default: whole frame)")
    ap.add_argument("--threshold", type=float, default=0.08, help="grey level above which a pixel is wet (default 0.08)")
    ap.add_argument("--min-area", type=int, default=3, help="smallest blob counted as a drop, in pixels (default 3)")
    ap.add_argument("--move", type=float, default=0.5, help="flow (px/frame) above which water counts as moving (default 0.5)")
    ap.add_argument("--lag", type=float, default=1.0, help="lag for the persistence correlation, seconds (default 1)")
    ap.add_argument("--dry-start", type=float, help="time the rain stopped (s): measure the drying time from there")
    ap.add_argument("--scale", type=float, default=0.5, help="analysis scale (default 0.5: half resolution)")
    ap.add_argument("--out", type=Path, help="directory for metrics.csv and summary.json (default: next to the input)")
    args = ap.parse_args()

    out = args.out or (args.source if args.source.is_dir() else args.source.parent) / "analysis"
    out.mkdir(parents=True, exist_ok=True)
    mask = None
    rows = []
    history: list[tuple[float, np.ndarray]] = []
    prev = None
    prev_t = 0.0
    for t, img in load_frames(args.source, args.fps):
        if args.scale != 1.0:
            img = cv2.resize(img, None, fx=args.scale, fy=args.scale, interpolation=cv2.INTER_AREA)
        if mask is None:
            if args.mask:
                m = cv2.imread(str(args.mask), cv2.IMREAD_GRAYSCALE)
                if m is None:
                    sys.exit(f"cannot read mask {args.mask}")
                mask = cv2.resize(m, (img.shape[1], img.shape[0]), interpolation=cv2.INTER_NEAREST) > 127
            else:
                mask = np.ones(img.shape, dtype=bool)
        area = max(int(mask.sum()), 1)
        wet = (img > args.threshold) & mask
        row = {"time_s": round(t, 3), "coverage": float(wet.sum()) / area}
        row["drops"], row["mean_drop_px"] = blob_stats(wet, args.min_area)
        if prev is not None:
            dt = max(t - prev_t, 1e-6)
            flow = cv2.calcOpticalFlowFarneback((prev * 255).astype(np.uint8), (img * 255).astype(np.uint8), None, 0.5, 3, 15, 3, 5, 1.2, 0)
            fx, fy = flow[..., 0], flow[..., 1]
            speed = np.hypot(fx, fy)
            moving = (speed > args.move) & mask & ((img > args.threshold) | (prev > args.threshold))
            row["moving_share"] = float(moving.sum()) / max(int(wet.sum()), 1)
            if moving.any():
                mx, my = float(fx[moving].mean()), float(fy[moving].mean())
                row["direction_deg"] = math.degrees(math.atan2(-my, mx))  # screen y grows downward: 90 = up
                row["speed_px_s"] = float(speed[moving].mean()) / dt / args.scale
            else:
                row["direction_deg"] = float("nan")
                row["speed_px_s"] = 0.0
            still = mask & (speed <= args.move)
            row["flicker"] = float(np.abs(img - prev)[still].mean()) if still.any() else 0.0
        # persistence: correlation with the wet map `lag` seconds ago (the newest frame at least that old)
        history.append((t, wet.astype(np.float32)))
        while len(history) > 1 and history[1][0] <= t - args.lag + 1e-6:
            history.pop(0)
        past_t, past = history[0]
        if t - past_t >= args.lag * 0.9:
            a, b = past[mask], wet[mask].astype(np.float32)
            if a.std() > 0 and b.std() > 0:
                row["persistence"] = float(np.corrcoef(a, b)[0, 1])
        rows.append(row)
        prev, prev_t = img, t

    if not rows:
        sys.exit("no frames analysed")
    keys = ["time_s", "coverage", "drops", "mean_drop_px", "moving_share", "direction_deg", "speed_px_s", "persistence", "flicker"]
    with open(out / "metrics.csv", "w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=keys)
        w.writeheader()
        for r in rows:
            w.writerow({k: r.get(k, "") for k in keys})

    def mean(key):
        v = [r[key] for r in rows if key in r and not (isinstance(r[key], float) and math.isnan(r[key]))]
        return float(np.mean(v)) if v else None

    # Mean direction as a vector average (angles wrap).
    vecs = [(math.cos(math.radians(r["direction_deg"])) * r["speed_px_s"], math.sin(math.radians(r["direction_deg"])) * r["speed_px_s"])
            for r in rows if "direction_deg" in r and not math.isnan(r["direction_deg"])]
    direction = math.degrees(math.atan2(sum(v[1] for v in vecs), sum(v[0] for v in vecs))) if vecs else None
    summary = {
        "frames": len(rows),
        "duration_s": rows[-1]["time_s"],
        "coverage_mean": mean("coverage"),
        "coverage_end": rows[-1]["coverage"],
        "drops_mean": mean("drops"),
        "mean_drop_px": mean("mean_drop_px"),
        "moving_share_mean": mean("moving_share"),
        "direction_deg_mean": direction,
        "speed_px_s_mean": mean("speed_px_s"),
        "persistence_mean": mean("persistence"),
        "flicker_mean": mean("flicker"),
    }
    if args.dry_start is not None:
        start = next((r for r in rows if r["time_s"] >= args.dry_start), None)
        if start and start["coverage"] > 0:
            target = start["coverage"] / math.e
            end = next((r for r in rows if r["time_s"] > start["time_s"] and r["coverage"] <= target), None)
            summary["drying_time_s"] = end["time_s"] - start["time_s"] if end else None
            summary["drying_note"] = "time for the wet coverage to fall to 1/e" if end else "coverage did not fall to 1/e within the recording"
    with open(out / "summary.json", "w", encoding="utf-8") as f:
        json.dump(summary, f, indent=2)
    print(json.dumps(summary, indent=2))
    print(f"metrics: {out / 'metrics.csv'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
