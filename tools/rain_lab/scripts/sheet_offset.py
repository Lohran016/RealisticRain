"""The water sheet's look against the sheet plan's section 5.6 targets, from rain_lab --debug-views-all shots.

rain_lab --debug-views-all writes, at every shot <stem>: <stem>.png (the picture), <stem>_offset.png (DebugView::Offset: red the
refraction offset of the water's surface over 50 px - total internal reflection reads 50 -, green the sheet's depth over 1 mm, blue the
share of the water there that is a drop's; before the fix3b step red was over 25 px and green over 0.3 mm: --legacy reads those) and
<stem>_sheet.png (DebugView::Sheet: red the depth over 0.3 mm, green its drawn cover, blue its turbidity). The back buffer is written
through an sRGB view, so every channel is decoded from sRGB first. The debug views draw only on the glass; elsewhere they hold the
picture, which tells the drawn glass apart.

The sheet's pixels: 30 um deep or more (the contact line's depth) with no drop within 6 px (blue 0.2 or more: a drop's lens and rim).
Per shot and state of that water:
  thin          a film under 50 um, its turbidity 0.5 or less; "interior": no water under 20 um or over 70 um within 4 px (the 30-50 um
                band is also every thicker sheet's ramp down to its contact line, one height texel wide: an edge, where the plan wants a
                line to show)
  mid           50-100 um, turbidity 0.5 or less
  driven        0.1-0.3 mm, turbidity 0.5 or less; "driven_thick" its 0.15-0.3 mm part (the look step's physics check of the plan's
                5-15 px: real roll waves give 5.8-11.6 px there, 3.9-5.8 px on 0.10-0.15 mm)
  deep          over 0.3 mm (rivulet heads, blade bands; with --legacy the green's clip at 0.3 mm)
  fresh         a turbidity over 0.5 (the air of a fresh hit's impacts, shaders/sheet.hlsl), any depth
it prints the refraction offset - median, 95th percentile (printed ">= clip (fails)" when it reaches the red channel's clip), the share
under 2 px and the share at the clip - and the blur, in windows of 32 x 32 px holding at least 60 % of the state:
  blur          the sigma (px) of the Gaussian whose blur of the clean scene (--clean, the lab's background without water) leaves as much
                fine detail - the energy of a difference of Gaussians of 0.8 and 1.6 px - as the shot shows there, the median over the
                windows that hold less fine detail than the clean scene;
  grain         the share of the windows that hold more fine detail than the clean scene (folded refraction, sparkle: no blur can
                explain it) and the median ratio of the shot's fine energy to the clean scene's over all windows;
  blur_mid      the same sigma from the coarser band (a difference of Gaussians of 1.6 and 3.2 px) over all windows: the blur at a few
                pixels, which pixel-scale grain does not hide.
With --control (the same scenario without the vehicle) the control's blur over the same pixels is printed beside it.

The contact line: the Sheet view's green is the sheet's cover as the resolve drew it, its line where that crosses 0.5. Every pixel within
6 px of the line (no drop within 6 px) gets its signed distance to it (px, positive inside the sheet: the crossing found to a tenth of a
pixel along the cover's gradient, then the pixels further out by their step count from it), and the shot's luminance (Rec. 709 of the
sRGB bytes) less the clean scene's is binned by that distance: the mean (a dark line is a dip, a bright one a peak) and the mean of its
absolute value. The line's lobes are read against the flanks 3-6 px out on either side: the dark and the bright lobe's depth or height
within 2 px of the line and their widths at half of it.

Targets (plan 5.6): thin film offset under 2 px, blur under 1 px; driven sheet median 5-15 px, p95 25 px or less, blur 2-4 px; fresh
hit blur 4-8 px; the contact line a dark and a bright line, 1-2 px each, no feather.

Usage:  python -I sheet_offset.py <scenario dir> [--clean build/wipers_s112.png] [--control <control scenario dir>] [--pass S]
                                  [--csv out.csv] [--edges-csv out.csv] [--legacy]
"""

import argparse
import csv
import os
import re
import sys

import numpy as np
from PIL import Image

SIGMAS = np.array([0.0, 0.35, 0.7, 1.0, 1.4, 2.0, 2.8, 4.0, 5.6, 8.0, 11.0, 16.0])
WINDOW = 32
BANDS = {"fine": (0.8, 1.6), "mid": (1.6, 3.2)}


def linear(c):
    c = c / 255.0
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def rgb(path):
    return np.asarray(Image.open(path).convert("RGB"), dtype=np.float64)


def luma(img):
    return 0.2126 * img[..., 0] + 0.7152 * img[..., 1] + 0.0722 * img[..., 2]


def dilate(mask, r):
    out = mask.copy()
    for _ in range(r):
        out = out | np.roll(out, 1, 0) | np.roll(out, -1, 0) | np.roll(out, 1, 1) | np.roll(out, -1, 1)
    return out


class Detail:
    """The difference-of-Gaussians energy of an image in a band, and of the clean scene blurred by each of SIGMAS (in Fourier space)."""

    def __init__(self, shape):
        h, w = shape
        fy = np.fft.fftfreq(h)[:, None]
        fx = np.fft.rfftfreq(w)[None, :]
        self.k2 = fx * fx + fy * fy
        self.shape = shape

    def band(self, spectrum, sigma, lo, hi):
        g = lambda s2: np.exp(-2.0 * np.pi * np.pi * s2 * self.k2)
        return np.fft.irfft2(spectrum * (g(sigma * sigma + lo * lo) - g(sigma * sigma + hi * hi)), s=self.shape)

    def energy(self, img, lo, hi, sigma=0.0):
        return self.band(np.fft.rfft2(img), sigma, lo, hi) ** 2


def windows(mask):
    h, w = mask.shape
    for y in range(0, h - WINDOW + 1, WINDOW):
        for x in range(0, w - WINDOW + 1, WINDOW):
            m = mask[y:y + WINDOW, x:x + WINDOW]
            if m.mean() >= 0.6:
                yield (slice(y, y + WINDOW), slice(x, x + WINDOW)), m


def blur_windows(e_shot, e_clean, mask):
    """Per window of the state: (the sigma whose blurred clean scene holds the shot's detail energy - interpolated on log energy -, or nan
    where the shot holds more than the clean scene: grain; the ratio of the shot's energy to the clean scene's)."""
    sig, ratio = [], []
    for win, m in windows(mask):
        shot = e_shot[win][m].mean()
        clean = np.array([e[win][m].mean() for e in e_clean])
        if clean[0] <= 1e-9:
            continue
        ratio.append(shot / clean[0])
        if shot >= clean[0]:
            sig.append(np.nan)
            continue
        if shot <= clean[-1]:
            sig.append(SIGMAS[-1])
            continue
        lc, ls = np.log(np.maximum(clean, 1e-12)), np.log(shot)
        k = int(np.nonzero(lc <= ls)[0][0])
        t = (lc[k - 1] - ls) / max(lc[k - 1] - lc[k], 1e-12)
        sig.append(SIGMAS[k - 1] + t * (SIGMAS[k] - SIGMAS[k - 1]))
    return np.array(sig), np.array(ratio)


EDGE_REACH = 6
EDGE_BIN = 0.5


def edge_distance(cover, valid):
    """Signed distance (px) of every valid pixel within EDGE_REACH px of the line cover = 0.5, positive inside; nan elsewhere.
    On the cover's ramp (a pixel or two wide) the distance is (cover - 0.5) / |gradient|; further out it is the nearest ramp pixel's
    plus the way to it, the nearest found by propagating ramp pixels' positions to their 8 neighbours, one pixel a step."""
    c = cover - 0.5
    gy, gx = np.gradient(cover)
    grad = np.hypot(gx, gy)
    ramp = valid & (cover > 0.02) & (cover < 0.98) & (grad > 0.02)
    h, w = cover.shape
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float64)
    seed_d = np.where(ramp, np.clip(c / np.maximum(grad, 1e-6), -2.0, 2.0), np.nan)
    sy, sx, sd = np.where(ramp, yy, np.nan), np.where(ramp, xx, np.nan), seed_d.copy()
    best = np.where(ramp, 0.0, np.inf)
    for _ in range(EDGE_REACH):
        for dy in (-1, 0, 1):
            for dx in (-1, 0, 1):
                if dy == 0 and dx == 0:
                    continue
                ny, nx, nd = (np.roll(np.roll(a, dy, 0), dx, 1) for a in (sy, sx, sd))
                way = np.hypot(yy - ny, xx - nx)
                better = np.isfinite(way) & (way < best)
                best = np.where(better, way, best)
                sy, sx, sd = np.where(better, ny, sy), np.where(better, nx, sx), np.where(better, nd, sd)
    dist = np.where(ramp, seed_d, sd + np.sign(c) * best)
    dist[~valid | (best > EDGE_REACH + 0.5)] = np.nan
    return dist


def edge_profile(dist, diff):
    bins = np.arange(-EDGE_REACH - 0.5, EDGE_REACH + 0.5 + 1e-9, EDGE_BIN)
    m = np.isfinite(dist) & (dist >= bins[0]) & (dist < bins[-1])
    which = np.digitize(dist[m], bins) - 1
    nb = len(bins) - 1
    cnt = np.bincount(which, minlength=nb)[:nb]
    mean = np.bincount(which, weights=diff[m], minlength=nb)[:nb] / np.maximum(cnt, 1)
    absd = np.bincount(which, weights=np.abs(diff[m]), minlength=nb)[:nb] / np.maximum(cnt, 1)
    return 0.5 * (bins[:-1] + bins[1:]), cnt, mean, absd


def lobe(x, y, sign, base, cnt):
    """The lobe of y - base within 2 px of the line (sign -1 a dip, +1 a peak; bins of fewer than 2 % of the fullest left out): its
    extreme, where, and its width at half (px)."""
    near = (np.abs(x) <= 2.0) & (cnt >= 0.02 * cnt.max())
    v = sign * (y - base)
    v_near = np.where(near, v, -np.inf)
    i = int(np.argmax(v_near))
    if not np.isfinite(v_near[i]) or v_near[i] <= 0:
        return 0.0, float("nan"), 0.0
    half = 0.5 * v[i]
    l, r = i, i
    while l > 0 and v[l - 1] > half:
        l -= 1
    while r < len(v) - 1 and v[r + 1] > half:
        r += 1
    return sign * v[i], x[i], (r - l + 1) * EDGE_BIN


def shots(folder):
    found = {}
    for f in os.listdir(folder):
        m = re.fullmatch(r"t(\d+\.\d+)_offset\.png", f)
        if m and os.path.exists(os.path.join(folder, f"t{m.group(1)}_sheet.png")) and os.path.exists(os.path.join(folder, f"t{m.group(1)}.png")):
            found[float(m.group(1))] = f"t{m.group(1)}"
    return dict(sorted(found.items()))


def median_or_nan(v):
    v = v[np.isfinite(v)]
    return float(np.median(v)) if len(v) else float("nan")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("folder")
    ap.add_argument("--clean", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "build", "wipers_s112.png"))
    ap.add_argument("--control", default="")
    ap.add_argument("--pass", dest="pass_t", type=float, default=float("nan"), help="the pass's time (s), for the labels")
    ap.add_argument("--csv", default="")
    ap.add_argument("--edges-csv", default="")
    ap.add_argument("--legacy", action="store_true", help="shots of builds before fix3b: red over 25 px, green over 0.3 mm")
    a = ap.parse_args()
    clip_px, depth_mm = (25.0, 0.3) if a.legacy else (50.0, 1.0)

    found = shots(a.folder)
    if not found:
        print(f"no shot with its _offset and _sheet views in {a.folder} (run rain_lab with --debug-views-all)")
        return 1
    # rain_lab resizes its background to the frame (WIC's Fant scaler); PIL's Hamming filter matches the shots' pixels off the glass
    # to half a level on average.
    size = Image.open(os.path.join(a.folder, next(iter(found.values())) + ".png")).size
    clean_rgb = np.asarray(Image.open(a.clean).convert("RGB").resize(size, Image.HAMMING), dtype=np.float64)
    clean_img = luma(clean_rgb)
    detail = Detail(clean_img.shape)
    edge_rows = []
    clean_spec = np.fft.rfft2(clean_img)
    e_clean = {b: [detail.band(clean_spec, s, lo, hi) ** 2 for s in SIGMAS] for b, (lo, hi) in BANDS.items()}
    control = shots(a.control) if a.control else {}
    rows = []
    for t, stem in found.items():
        base = os.path.join(a.folder, stem)
        pic, off_img, sheet_img = rgb(base + ".png"), rgb(base + "_offset.png"), rgb(base + "_sheet.png")
        drawn = np.abs(off_img - pic).sum(axis=2) > 6
        offset = clip_px * linear(off_img[..., 0])
        depth = depth_mm * linear(off_img[..., 1])
        clipped_depth = off_img[..., 1] >= 254.5 if a.legacy else np.zeros(depth.shape, bool)
        drop = linear(off_img[..., 2])
        turb = linear(sheet_img[..., 2])
        sheet = drawn & (depth >= 0.030) & ~dilate(drop >= 0.2, 6)
        calm = turb <= 0.5
        thin = sheet & (depth < 0.050) & calm
        edge_near = dilate(drawn & ((depth < 0.020) | (depth > 0.070)), 4)
        driven = sheet & (depth >= 0.100) & (depth <= 0.300) & calm & ~clipped_depth
        states = {
            "thin": thin,
            "thin_interior": thin & ~edge_near,
            "mid": sheet & (depth >= 0.050) & (depth < 0.100) & calm,
            "driven": driven,
            "driven_thick": driven & (depth >= 0.150),
            "deep": sheet & ((depth > 0.300) | clipped_depth) & calm,
            "fresh": sheet & ~calm,
        }
        luma_pic = luma(pic)
        e_shot = {b: detail.energy(luma_pic, lo, hi) for b, (lo, hi) in BANDS.items()}
        e_ctl = None
        if control:
            tc = min(control, key=lambda v: abs(v - t))
            if abs(tc - t) < 0.06:
                lc = luma(rgb(os.path.join(a.control, control[tc] + ".png")))
                e_ctl = {b: detail.energy(lc, lo, hi) for b, (lo, hi) in BANDS.items()}
        label = f"t {t:6.3f}" + (f" (pass {t - a.pass_t:+.2f})" if np.isfinite(a.pass_t) else "")
        print(f"{label}: sheet on {100.0 * sheet.sum() / max(drawn.sum(), 1):.1f} % of the drawn glass")
        for name, m in states.items():
            n = int(m.sum())
            row = {"time_s": t, "state": name, "pixels": n}
            if n >= 50:
                v = offset[m]
                p95 = np.percentile(v, 95)
                row.update(median_px=np.median(v), p95_px=p95, under2_share=(v < 2.0).mean(), clip_share=(v >= clip_px - 0.1).mean())
                sig, ratio = blur_windows(e_shot["fine"], e_clean["fine"], m)
                sig_mid, _ = blur_windows(e_shot["mid"], e_clean["mid"], m)
                row.update(windows=len(ratio), blur_px=median_or_nan(sig), grain_share=float(np.mean(~np.isfinite(sig))) if len(sig) else float("nan"),
                           fine_ratio=float(np.median(ratio)) if len(ratio) else float("nan"),
                           blur_mid_px=float(np.median(np.where(np.isfinite(sig_mid), sig_mid, 0.0))) if len(sig_mid) else float("nan"))
                if e_ctl is not None:
                    sc, _ = blur_windows(e_ctl["fine"], e_clean["fine"], m)
                    scm, _ = blur_windows(e_ctl["mid"], e_clean["mid"], m)
                    row["control_blur_px"] = median_or_nan(sc)
                    row["control_blur_mid_px"] = float(np.median(np.where(np.isfinite(scm), scm, 0.0))) if len(scm) else float("nan")
                p95_text = f">= {clip_px:.0f} (fails)" if p95 >= clip_px - 0.1 else f"{p95:5.2f}"
                text = (f"  {name:13s} n {n:7d}  offset median {row['median_px']:5.2f} p95 {p95_text} px, under 2 px {100 * row['under2_share']:5.1f} %, "
                        f"at the clip {100 * row['clip_share']:4.1f} %")
                if len(ratio):
                    text += (f"  blur {row['blur_px']:5.2f} px, grain {100 * row['grain_share']:4.1f} % (fine x{row['fine_ratio']:.2f}), blur_mid "
                             f"{row['blur_mid_px']:5.2f} px ({row['windows']} windows)")
                else:
                    text += "  blur - (no window)"
                if "control_blur_px" in row:
                    text += f"; control {row['control_blur_px']:5.2f} / mid {row['control_blur_mid_px']:5.2f} px"
                print(text)
            else:
                print(f"  {name:13s} n {n:7d}")
            rows.append(row)
        # The contact line as drawn (the Sheet view's green), away from drops, against the clean scene.
        drawn_cover = linear(sheet_img[..., 1])
        dist = edge_distance(drawn_cover, drawn & ~dilate(drop >= 0.2, 6))
        x, cnt, mean, absd = edge_profile(dist, luma_pic - clean_img)
        if cnt.sum() >= 500:
            flank = (np.abs(x) >= 3.0) & (cnt >= 0.02 * cnt.max())
            base_out = mean[flank & (x < 0)].mean() if np.any(flank & (x < 0)) else 0.0
            base_in = mean[flank & (x > 0)].mean() if np.any(flank & (x > 0)) else 0.0
            base = 0.5 * (base_out + base_in)
            dark, dark_at, dark_w = lobe(x, mean, -1, base, cnt)
            bright, bright_at, bright_w = lobe(x, mean, +1, base, cnt)
            abs_flank = absd[flank].mean() if np.any(flank) else 0.0
            line_abs, line_at, line_w = lobe(x, absd, +1, abs_flank, cnt)
            print(f"  contact line: {int(np.isfinite(dist).sum())} px within {EDGE_REACH} px; luminance less the clean scene off the sheet "
                  f"{base_out:+.2f}, inside {base_in:+.2f}; dark lobe {dark:+.2f} at {dark_at:+.2f} px, {dark_w:.1f} px wide; bright lobe "
                  f"{bright:+.2f} at {bright_at:+.2f} px, {bright_w:.1f} px wide; |difference| {line_abs:+.2f} over its flanks at {line_at:+.2f} px, "
                  f"{line_w:.1f} px wide")
            for xi, ci, mi, ai in zip(x, cnt, mean, absd):
                edge_rows.append({"time_s": t, "dist_px": xi, "pixels": int(ci), "mean": mi, "abs": ai})
    if a.edges_csv:
        with open(a.edges_csv, "w", newline="") as f:
            w = csv.DictWriter(f, fieldnames=["time_s", "dist_px", "pixels", "mean", "abs"])
            w.writeheader()
            for r in edge_rows:
                w.writerow({k: (f"{v:.4f}" if isinstance(v, float) else v) for k, v in r.items()})
    if a.csv:
        keys = ["time_s", "state", "pixels", "median_px", "p95_px", "under2_share", "clip_share", "windows", "blur_px", "grain_share", "fine_ratio",
                "blur_mid_px", "control_blur_px", "control_blur_mid_px"]
        with open(a.csv, "w", newline="") as f:
            w = csv.DictWriter(f, fieldnames=keys)
            w.writeheader()
            for r in rows:
                w.writerow({k: (f"{r[k]:.4f}" if isinstance(r.get(k), float) else r.get(k, "")) for k in keys})
    return 0


if __name__ == "__main__":
    sys.exit(main())
