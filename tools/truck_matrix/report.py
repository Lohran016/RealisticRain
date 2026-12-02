#!/usr/bin/env python3
"""Evaluates a per-truck validation run (trucks_matrix.ps1) against the plan's pass/fail thresholds (plan step 14).

Input: the run folder (<plugins>\\RealisticRainCaptures\\runs\\<runId>) with run.json and trucks\\<key>.json, the raw
measurements of each truck. Output, in the same folder:
  summary.tsv  one row per evaluated truck (the suite resumes from it): key, verdict, arms expected/measured, blade
               length error %, lock seconds, worst tracked %, worst leak ratio, worst blade cover %, glass cover %,
               failed checks, then tier and the number of unmeasured checks
  summary.md   the report in pt-BR (no HTML): summary table, failures grouped by check, unmeasured checks, contact
               sheets per truck; every number is a measured one, tagged [obs]
and, in each trucks\\<key>.json, the evaluation: verdict, level, checks[], glass, cal, arms, cells[].pass/fails/na,
blocks.*.pass/fails/na.

Verdicts: PASS (every measured check passes, every required one measured), FAIL (a check failed), INCONCLUSIVE (no
failure, but a required check could not be measured or a test condition was not met: wiper mode not reached, truck
rolling, pause or camera switch not confirmed), BLOCKED (the truck switch failed), INCOMPLETE (the run stopped inside
the truck), SMOKE_OK (smoke run: the switch worked). A status field the plugin does not report leaves its checks 'n/a',
never a pass; checks that need only the plan's extra fields (wiperCal, wiperArms, glassCover, armFallback, window water)
do not make a truck INCONCLUSIVE when unmeasured, but are listed.

Usage:
  python -I tools/truck_matrix/report.py <run dir> [--thresholds overrides.json] [--no-sheets]
"""
from __future__ import annotations

import argparse
import csv
import json
import math
import re
import sys
from pathlib import Path

# Plan step 14, initial values; re-baseline them on T1 before T2 (--thresholds overrides any of them).
THRESHOLDS = {
    "blade_len_tol": 0.15,         # blade length (length - inner) within +-15 % of blade_len_ref
    "sigma_s_mm": 20.0,            # weak-direction pivot uncertainty after convergence
    "pivot_drift_mm": 10.0,        # pivot movement from convergence to the end of the truck
    "lock_s": 60.0,                # time to lock
    "none_s": 8.0,                 # drive 'none' with the game's wipers on and the glass in view
    "tracked_min": 0.90,           # (tracked + borrowed) / frames, per arm, in-view frames
    "lost_max": 0.03,
    "missing_max": 0.07,
    "drive_tracked_min": 0.95,     # in-view status reads with drive 'tracked'
    "blade_cover_min": 0.90,       # explained / moving blade texels
    "leak_ratio_max": 0.05,        # leaked / under - informative only: it counts drops in the blade's footprint just
    "leaked_per_s_arm_max": 2.0,   # ahead of the wall too (s42/s43: over 47 % on well-aligned blades)
    "game_fed_min": 0.98,          # per arm, frames fed by the game's own blade (its rain running)
    "seen_offset_max_deg": 3.0,    # per arm, |mean| of the blade seen in the depth minus the game's, along the stroke
    "seen_min_frames": 300,        # fewer compared frames: the offset is not measured
    "glass_inside_min": 0.97,      # game-glass windshield pixels inside the fitted pane, head 0
    "glass_out_max": 0.015,        # each of outL / outR / outB / outT
    "harmless_pivot_mm": 5.0,      # Alt+R harmless change: pivots unchanged
    "revert_pivot_mm": 10.0,       # Alt+R AutoCalibrate / FOV: pivots back after the revert
    "revert_tracked_min": 0.90,    # ... and the tracker in the 10 s after it
    "pause_water_drop_max": 0.20,  # window water across a pause
    "gpu_ms_max": 1.0,
    "fps_drop_max": 0.10,          # below the truck's own first matrix cell
    "min_frames": 30,              # fewer in-view tracker frames: the per-arm shares are not measured
    "parked_kmh": 2.0,             # the truck's real speed (scenario speeds are overrides)
    "mode_share_min": 0.90,        # status reads in the cell's wiper mode
}

# Check descriptions for summary.md (pt-BR).
DESC = {
    "arms.count": "número de braços medido = esperado",
    "arms.countStable": "o número de braços nunca cai depois de medido (contagem, cabeça, soak, Alt+R)",
    "arms.bladeLen": "comprimento da palheta (length − inner) dentro de ±15 % da referência",
    "arms.sigmaS": "σs < 2 cm depois de convergir",
    "arms.pivotDrift": "deriva do pivô < 1 cm depois de convergir",
    "cal.lock": "tempo até travar ≤ 60 s",
    "cal.countDrops": "countDrops = 0",
    "cal.newSetsAfterLock": "newSets depois de travar = 0",
    "cal.appliesAfterConverged": "appliesAfterConverged = 0",
    "drive.noneS": "drive 'none' com os limpadores ligados ≤ 8 s",
    "track.tracked": "tracked + borrowed ≥ 90 % por braço",
    "track.lost": "lost ≤ 3 % por braço",
    "track.missing": "missing ≤ 7 % por braço",
    "drive.tracked": "drive 'game' ou 'tracked' (palhetas reais) ≥ 95 % do tempo em vista",
    "track.fallback": "nenhum fallback do watchdog",
    "wipe.bladeCover": "bladeCover (explained / moving) ≥ 90 %",
    "wipe.leakRatio": "leakRatio (leaked / under), só informativo (conta também gotas logo à frente da parede)",
    "wipe.leakedPerS": "gotas sob a palheta não carregadas por segundo por braço, só informativo",
    "game.armsFromGame": "braços ajustados às palhetas do próprio jogo",
    "game.fed": "cada palheta alimentada pelo jogo ≥ 98 % dos quadros",
    "game.seenOffset": "palheta vista na profundidade × palheta do jogo: |média| ≤ 3° ao longo do curso",
    "glass.inside": "vidro do jogo dentro do para-brisa ajustado ≥ 97 % (cabeça a 0°)",
    "glass.out": "cada borda (outL / outR / outB / outT) ≤ 1,5 %",
    "glass.size": "tamanho medido × front_size_ref (só informativo)",
    "cfg.count": "Alt+R: mesmo número de braços",
    "cfg.harmlessPivots": "Alt+R inofensivo: pivôs inalterados (5 mm)",
    "cfg.harmlessNewSets": "Alt+R inofensivo: nenhum newSet",
    "cfg.revertPivots": "Alt+R AutoCalibrate/FOV revertido: pivôs de volta (1 cm)",
    "cfg.revertTracked": "Alt+R AutoCalibrate/FOV revertido: rastreio ≥ 90 % nos 10 s seguintes",
    "pause.lowered": "nenhum 'glass lowered' no soak (pausas e trocas de câmera)",
    "pause.windowWater": "água da janela cai ≤ 20 % numa pausa",
    "cost.gpu": "gpuTotalMs ≤ 1,0",
    "cost.fps": "fps no máximo 10 % abaixo da 1ª célula",
    "store.entry": "store de teste com a entrada do caminhão",
    "cond.wiperMode": "condição: modo do limpador do jogo alcançado",
    "cond.parked": "condição: caminhão parado (velocidade real ≤ 2 km/h)",
    "cond.pause": "condição: pausa e retomada confirmadas",
    "cond.camera": "condição: troca de câmera e volta ao interior confirmadas",
}

PASS, FAIL, NA = "PASS", "FAIL", "n/a"
SUMMARY_COLUMNS = ["key", "verdict", "arms_expected", "arms_measured", "blade_len_err_pct", "lock_s", "worst_tracked_pct",
                   "worst_leak_ratio", "worst_blade_cover_pct", "glass_cover_pct", "failed_checks", "tier", "na_checks"]


# --- Small helpers ---------------------------------------------------------------------------------------------------

def num(x):
    """A finite float, or None (missing, 'n/a', a string that is not a number)."""
    if x is None or isinstance(x, bool):
        return None
    try:
        v = float(x)
    except (TypeError, ValueError):
        return None
    return v if math.isfinite(v) or math.isinf(v) else None


def ratio(a, b):
    a, b = num(a), num(b)
    if a is None or b is None or b <= 0:
        return None
    return a / b


def get(obj, path, default=None):
    """obj['a']['b'][0] by 'a.b.0'; default when any part is missing."""
    cur = obj
    for part in path.split("."):
        if cur is None:
            return default
        if isinstance(cur, list):
            if not part.isdigit() or int(part) >= len(cur):
                return default
            cur = cur[int(part)]
        elif isinstance(cur, dict):
            if part not in cur:
                return default
            cur = cur[part]
        else:
            return default
    return default if cur is None else cur


def as_list(x):
    if x is None:
        return []
    return x if isinstance(x, list) else [x]


def tsv_num(x, digits=1):
    v = num(x)
    if v is None:
        return "n/a"
    if math.isinf(v):
        return "inf"
    return f"{v:.{digits}f}"


def br(x, digits=2):
    """A number for summary.md: decimal comma (pt-BR)."""
    v = num(x)
    if v is None:
        return "n/a"
    if math.isinf(v):
        return "∞"
    return f"{v:.{digits}f}".replace(".", ",")


def pivot_xy(arm):
    p = arm.get("pivot") if isinstance(arm, dict) else None
    if isinstance(p, list) and len(p) >= 2:
        return num(p[0]), num(p[1])
    if isinstance(p, dict):
        return num(p.get("x")), num(p.get("y"))
    return None, None


def match_arms(a, b):
    """Pairs of arms of two layouts: by id when both carry ids, else by position."""
    a, b = as_list(a), as_list(b)
    if a and b and all(isinstance(x, dict) and "id" in x for x in a + b):
        by_id = {x["id"]: x for x in b}
        return [(x, by_id.get(x["id"])) for x in a]
    return [(x, b[i] if i < len(b) else None) for i, x in enumerate(a)]


def pivot_shift_mm(a, b):
    """Largest pivot movement between two layouts (mm); None when a pivot cannot be compared; inf for a lost arm."""
    pairs = match_arms(a, b)
    if not pairs:
        return None
    worst = 0.0
    for x, y in pairs:
        if y is None:
            return math.inf
        (x0, y0), (x1, y1) = pivot_xy(x), pivot_xy(y)
        if None in (x0, y0, x1, y1):
            return None
        worst = max(worst, 1000.0 * math.hypot(x1 - x0, y1 - y0))
    return worst


def parse_glass(text):
    """'game glass d=1.14 rake=8.0 w=2.29 h=0.83 bottom=-0.58 x=+0.72; left ...' -> the windshield's numbers."""
    if not isinstance(text, str):
        return {}
    first = text.split(";")[0]
    out = {}
    for k, v in re.findall(r"\b(d|rake|w|h|bottom|x)=([+-]?\d+(?:\.\d+)?)", first):
        out[{"d": "dist"}.get(k, k)] = float(v)
    return out


# --- Checks ----------------------------------------------------------------------------------------------------------

class Checks:
    """kind: 'plugin' (the plugin's behaviour), 'condition' (the test itself), 'report' (information only).
    required: measured from contract fields only; an unmeasured required check makes the truck INCONCLUSIVE."""

    def __init__(self):
        self.items = []

    def add(self, cid, scope, value, ok, limit, required=True, kind="plugin", detail=""):
        result = NA if ok is None else (PASS if ok else FAIL)
        self.items.append({"id": cid, "scope": scope, "value": value, "limit": limit, "result": result,
                           "required": required, "kind": kind, "detail": detail})
        return result

    def of(self, scope_prefix):
        return [c for c in self.items if c["scope"] == scope_prefix or c["scope"].startswith(scope_prefix + " ")]


def arm_shares(track, T):
    """Per arm (tracked+borrowed, lost, missing) shares of its frames; None for an arm with too few frames."""
    out = []
    for a in as_list(track):
        frames = num(get(a, "frames"))
        if frames is None or frames < T["min_frames"]:
            out.append(None)
            continue
        tb = (num(get(a, "tracked", 0)) or 0) + (num(get(a, "borrowed", 0)) or 0)
        out.append({"tb": tb / frames, "lost": (num(get(a, "lost", 0)) or 0) / frames,
                    "missing": (num(get(a, "missing", 0)) or 0) / frames, "frames": frames})
    return out


def eval_window(ck, scope, w, T, n_arms, fps_ref=None, cost=True):
    """The tracker, wiping and cost checks of one window (a matrix cell or the soak). Returns its metrics."""
    m = {"worst_tb": None, "leak_ratio": None, "blade_cover": None}
    # Test conditions: the wiper mode the cell asked for, a parked truck.
    modes = w.get("wiperModes") or {}
    want = w.get("mode")
    valid = True
    if modes and want is not None:
        total = sum(num(v) or 0 for v in modes.values())
        mode_share = (num(modes.get(str(want))) or 0) / total if total else None
        r = ck.add("cond.wiperMode", scope, mode_share, None if mode_share is None else mode_share >= T["mode_share_min"],
                   f"≥ {T['mode_share_min']:.0%} no modo {want}", kind="condition", detail=json.dumps(modes))
        valid = r != FAIL
    speed = num(w.get("realSpeedMaxKmh"))
    ck.add("cond.parked", scope, speed, None if speed is None else speed <= T["parked_kmh"], f"≤ {T['parked_kmh']} km/h",
           kind="condition")
    na_why = "" if valid else "modo do limpador não alcançado"

    def gated(ok):
        return ok if valid else None

    shares = arm_shares(w.get("armTrack"), T)
    measured = [s for s in shares if s is not None]
    detail = " | ".join("a{}: {}".format(i, "poucos quadros" if s is None else
                                         f"tb {s['tb']:.1%} lost {s['lost']:.1%} miss {s['missing']:.1%} ({s['frames']:.0f} q)")
                        for i, s in enumerate(shares)) or "armTrack ausente"
    if measured:
        tb = min(s["tb"] for s in measured)
        lost = max(s["lost"] for s in measured)
        miss = max(s["missing"] for s in measured)
        m["worst_tb"] = tb
        ck.add("track.tracked", scope, tb, gated(tb >= T["tracked_min"]), f"≥ {T['tracked_min']:.0%}", detail=na_why or detail)
        ck.add("track.lost", scope, lost, gated(lost <= T["lost_max"]), f"≤ {T['lost_max']:.0%}", detail=na_why or detail)
        ck.add("track.missing", scope, miss, gated(miss <= T["missing_max"]), f"≤ {T['missing_max']:.0%}", detail=na_why or detail)
    else:
        for cid in ("track.tracked", "track.lost", "track.missing"):
            ck.add(cid, scope, None, None, "", detail=detail)

    drive = w.get("drive") or {}
    in_view = (num(w.get("inView")) or 0) - (num(drive.get("unknown")) or 0)
    # 'game' (the game's blades read) and 'tracked' (followed in the picture) both wipe with the real blades.
    share = ratio((num(drive.get("tracked")) or 0) + (num(drive.get("game")) or 0), in_view) if in_view > 0 else None
    ck.add("drive.tracked", scope, share, gated(None if share is None else share >= T["drive_tracked_min"]),
           f"≥ {T['drive_tracked_min']:.0%}", detail=na_why or json.dumps(drive))

    fb = w.get("fallbackSeen")
    ck.add("track.fallback", scope, fb, None if fb is None else gated(fb is False), "nenhum", required=False)

    cover = ratio(get(w, "bladeCover.explained"), get(w, "bladeCover.moving"))
    m["blade_cover"] = cover
    ck.add("wipe.bladeCover", scope, cover, gated(None if cover is None else cover >= T["blade_cover_min"]),
           f"≥ {T['blade_cover_min']:.0%}", detail=na_why or json.dumps(w.get("bladeCover")))

    under, leaked = num(get(w, "leak.under")), num(get(w, "leak.leaked"))
    lr = ratio(leaked, under)
    m["leak_ratio"] = lr
    ck.add("wipe.leakRatio", scope, lr, None, "informativo", required=False,
           detail=na_why or ("nenhuma gota sob a palheta" if under == 0 else json.dumps(w.get("leak"))))

    secs = num(w.get("windowS"))
    per_arm = [num(v) for v in as_list(get(w, "leak.perArm"))]
    if secs and per_arm and None not in per_arm:
        lps, how = max(per_arm) / secs, "por braço"
    elif secs and leaked is not None and n_arms:
        lps, how = leaked / secs / n_arms, "total ÷ braços (sem leak.perArm)"
    else:
        lps, how = None, "leak ausente"
    ck.add("wipe.leakedPerS", scope, lps, None, "informativo", required=False, detail=na_why or how)

    # The game's own blades: arms fitted to them, each fed every frame, and lying where the blade is seen.
    from_game = w.get("wiperArmsFromGame")
    ck.add("game.armsFromGame", scope, from_game, None if from_game is None else gated(from_game is True), "sim",
           detail=na_why or str(w.get("gameBlades") or ""))
    fed = []
    for a in as_list(w.get("armTrack")):
        frames, g = num(get(a, "frames")), num(get(a, "game"))
        fed.append(None if frames is None or g is None or frames < T["min_frames"] else g / frames)
    fed_measured = [f for f in fed if f is not None]
    worst_fed = min(fed_measured) if fed_measured else None
    m["worst_game_fed"] = worst_fed
    ck.add("game.fed", scope, worst_fed, gated(None if worst_fed is None else worst_fed >= T["game_fed_min"]),
           f"≥ {T['game_fed_min']:.0%}", detail=na_why or " | ".join("a{}: {}".format(i, "n/a" if f is None else f"{f:.1%}") for i, f in enumerate(fed)))
    offs = []
    for a in as_list(w.get("bladeSeenAhead")):
        n, mean = num(get(a, "frames")), num(get(a, "meanDeg"))
        offs.append(None if n is None or mean is None or n < T["seen_min_frames"] else mean)
    off_measured = [abs(o) for o in offs if o is not None]
    worst_off = max(off_measured) if off_measured else None
    m["worst_seen_offset_deg"] = worst_off
    ck.add("game.seenOffset", scope, worst_off, gated(None if worst_off is None else worst_off <= T["seen_offset_max_deg"]),
           f"≤ {T['seen_offset_max_deg']}°", detail=na_why or json.dumps(w.get("bladeSeenAhead")))

    if cost:
        gpu = num(w.get("gpuMs"))
        ck.add("cost.gpu", scope, gpu, None if gpu is None else gpu <= T["gpu_ms_max"], f"≤ {T['gpu_ms_max']} ms")
        fps = num(w.get("fps"))
        if fps_ref is not None:
            ok = None if fps is None else fps >= (1.0 - T["fps_drop_max"]) * fps_ref
            ck.add("cost.fps", scope, fps, ok, f"≥ {(1.0 - T['fps_drop_max']) * fps_ref:.0f} (1ª célula {fps_ref:.0f})")

    # The derived numbers of the window (plan step 15 cells[]), next to the raw counters.
    def pct(a, b):
        r = ratio(a, b)
        return None if r is None else round(100 * r, 2)
    w["metrics"] = {
        "arms": [{k: pct(get(a, k, 0), get(a, "frames")) for k in ("tracked", "borrowed", "missing", "lost", "still")}
                 for a in as_list(w.get("armTrack"))],
        "leakRatio": lr,
        "leakedPerS": [None if secs is None or v is None else round(v / secs, 3) for v in per_arm] if per_arm else
                      ([round(lps, 3)] * n_arms if lps is not None and n_arms else []),
        "bladeCoverPct": None if cover is None else round(100 * cover, 2),
        "driveTrackedPct": None if share is None else round(100 * share, 2),
    }
    return m


def acc_delta(res, a, b, key):
    """Counter increase between two accumulator snapshots of the suite (None when the field was never reported)."""
    va, vb = num(get(res, f"acc.{a}.{key}")), num(get(res, f"acc.{b}.{key}"))
    if vb is None:
        return None
    return vb - (va or 0.0)


def evaluate(res, T):
    ck = Checks()
    expected = num(get(res, "expected.arms"))
    measure = res.get("measure") or {}
    missing = set(res.get("missingFields") or [])
    lock_count = num(measure.get("armCount"))

    # Arms.
    ck.add("arms.count", "caminhão", lock_count, None if lock_count is None or expected is None else lock_count == expected,
           f"= {expected:.0f}" if expected is not None else "")
    arms = as_list(measure.get("arms"))
    ref = num(get(res, "expected.bladeLen"))
    errs = []
    for a in arms:
        length, inner = num(get(a, "length")), num(get(a, "inner"))
        if length is not None and inner is not None and ref:
            errs.append((length - inner - ref) / ref)
    blade_err = max(errs, key=abs) if errs else None
    ck.add("arms.bladeLen", "caminhão", blade_err, None if blade_err is None else abs(blade_err) <= T["blade_len_tol"],
           f"±{T['blade_len_tol']:.0%} de {ref} m", required=False)
    sig = [num(get(a, "quality.sigmaSMm")) for a in arms]
    sig = [s for s in sig if s is not None]
    ck.add("arms.sigmaS", "caminhão", max(sig) if sig else None, (max(sig) < T["sigma_s_mm"]) if sig else None,
           f"< {T['sigma_s_mm']:.0f} mm", required=False)
    drift = pivot_shift_mm(arms, res.get("armsEnd"))
    ck.add("arms.pivotDrift", "caminhão", drift, None if drift is None else drift < T["pivot_drift_mm"],
           f"< {T['pivot_drift_mm']:.0f} mm", required=False)

    # Calibration stability.
    lock = num(measure.get("pluginTimeToLockS"))
    lock_how = "wiperCal.timeToLockS"
    if lock is None:
        lock, lock_how = num(measure.get("lockS")), "até wiperArmsMeasured (script)"
        if lock is None and measure:
            lock, lock_how = math.inf, "não mediu em 90 s"
    ck.add("cal.lock", "caminhão", lock, None if lock is None else lock <= T["lock_s"], f"≤ {T['lock_s']:.0f} s", detail=lock_how)
    for cid, key, a in (("cal.countDrops", "countDrops", "atLoad"), ("cal.newSetsAfterLock", "newSets", "atLock"),
                        ("cal.appliesAfterConverged", "appliesAfterConverged", "atLoad")):
        v = acc_delta(res, a, "end", key)
        ck.add(cid, "caminhão", v, None if v is None else v == 0, "= 0", required=False)
    none_s = None if "wiperDrive" in missing else num(res.get("noneSecondsWipersOn"))
    ck.add("drive.noneS", "caminhão", none_s, None if none_s is None else none_s <= T["none_s"], f"≤ {T['none_s']:.0f} s")

    def count_stable(scope, window):
        # The count vote must never lower the measured count: matrix, head block (side windows), soak, Alt+R.
        if lock_count is not None:
            v = num(window.get("armCountMin")) if isinstance(window, dict) else None
            ck.add("arms.countStable", scope, v, None if v is None else v >= lock_count, f"≥ {lock_count:.0f}")

    # Matrix cells.
    n_arms = int(lock_count or expected or 0)
    cells = as_list(res.get("cells"))
    fps_ref = num(cells[0].get("fps")) if cells else None
    metrics = []
    for i, c in enumerate(cells):
        scope = f"célula {c.get('id')}"
        metrics.append(eval_window(ck, scope, c, T, n_arms, None if i == 0 else fps_ref))
        count_stable(scope, c)
        own = ck.of(scope)
        c["fails"] = sorted({x["id"] for x in own if x["result"] == FAIL and x["kind"] == "plugin"})
        c["na"] = sorted({x["id"] for x in own if x["result"] == NA})
        c["pass"] = not c["fails"]

    # Head block: the count must hold looking at the side windows; its tracker shares are information.
    head = get(res, "blocks.head") or {}
    for s in as_list(head.get("steps")):
        count_stable(f"cabeça {s.get('head')}°", s)
    # Soak: the matrix's tracker / wiping thresholds over the whole soak.
    soak = get(res, "blocks.soak") or {}
    if soak:
        eval_window(ck, "soak", soak, T, n_arms, cost=False)
        count_stable("soak", soak)
        for cam in as_list(soak.get("cameraSwitches")):
            ok = bool(cam.get("leftInterior")) and bool(cam.get("backInterior"))
            ck.add("cond.camera", "soak", ok, ok, "confirmada", kind="condition")
    # Alt+R block.
    cfg = get(res, "blocks.config") or {}
    for ch in as_list(cfg.get("changes")):
        scope = f"Alt+R {ch.get('name')}"
        cb, ca = num(ch.get("countBefore")), num(ch.get("countAfter"))
        dmin = num(get(ch, "during.armCountMin"))
        amin = num(get(ch, "after.armCountMin"))
        low = min([v for v in (ca, dmin, amin) if v is not None], default=None)
        ck.add("cfg.count", scope, low, None if cb is None or low is None else low >= cb, f"≥ {cb:.0f}" if cb is not None else "")
        shift = pivot_shift_mm(ch.get("armsBefore"), ch.get("armsAfter"))
        if ch.get("kind") == "harmless":
            ck.add("cfg.harmlessPivots", scope, shift, None if shift is None else shift <= T["harmless_pivot_mm"],
                   f"≤ {T['harmless_pivot_mm']:.0f} mm", required=False)
            ns = num(get(ch, "accDelta.newSets"))
            ck.add("cfg.harmlessNewSets", scope, ns, None if ns is None else ns == 0, "= 0", required=False)
        else:
            ck.add("cfg.revertPivots", scope, shift, None if shift is None else shift <= T["revert_pivot_mm"],
                   f"≤ {T['revert_pivot_mm']:.0f} mm", required=False)
            sh = [s for s in arm_shares(get(ch, "after.armTrack"), T) if s is not None]
            tb = min(s["tb"] for s in sh) if sh else None
            ck.add("cfg.revertTracked", scope, tb, None if tb is None else tb >= T["revert_tracked_min"],
                   f"≥ {T['revert_tracked_min']:.0%}")

    # Pauses and camera switches (inside the soak).
    if soak:
        lowered = acc_delta(res, "soakStart", "soakEnd", "lowered")
        ck.add("pause.lowered", "soak", lowered, None if lowered is None else lowered == 0, "= 0")
    for ev in as_list(get(res, "blocks.pause.events")):
        scope = f"pausa t={ev.get('t')} s"
        ok = bool(ev.get("pausedOk")) and bool(ev.get("resumedOk"))
        ck.add("cond.pause", scope, ok, ok, "confirmada", kind="condition")
        before, after = num(ev.get("windowWaterBefore")), num(ev.get("windowWaterAfter"))
        drop = (before - after) / before if before and after is not None and before > 0 else None
        ck.add("pause.windowWater", scope, drop, None if drop is None else drop <= T["pause_water_drop_max"],
               f"≤ {T['pause_water_drop_max']:.0%}", required=False)

    # Glass (head 0).
    views = as_list(res.get("glassViews"))
    v0 = next((v for v in views if num(v.get("head")) == 0), views[0] if views else {})
    gc = v0.get("glassCover") if isinstance(v0, dict) else None
    glass_px = num(get(gc, "glass"))
    inside = ratio(get(gc, "inside"), glass_px)
    ck.add("glass.inside", "vidro 0°", inside, None if inside is None else inside >= T["glass_inside_min"],
           f"≥ {T['glass_inside_min']:.0%}", required=False)
    outs = {k: ratio(get(gc, k), glass_px) for k in ("outL", "outR", "outB", "outT")}
    worst_out = max(((k, v) for k, v in outs.items() if v is not None), key=lambda kv: kv[1], default=(None, None))
    ck.add("glass.out", "vidro 0°", worst_out[1], None if worst_out[1] is None else worst_out[1] <= T["glass_out_max"],
           f"≤ {T['glass_out_max']:.1%}", required=False, detail=worst_out[0] or "glassCover ausente")
    g = parse_glass(v0.get("glass") if isinstance(v0, dict) else None)
    size_ref = str(get(res, "expected.frontSize", ""))
    try:
        rw, rh = (float(x) for x in size_ref.split("x"))
    except ValueError:
        rw = rh = None
    if g.get("w") is not None and rw:
        ck.add("glass.size", "vidro 0°", f"{g['w']:.2f}x{g.get('h', float('nan')):.2f}", True, size_ref, required=False,
               kind="report", detail=f"{g['w'] / rw:.0%} × {g.get('h', 0) / rh:.0%} do vidro do jogo")

    # Test wiper store.
    store = res.get("store")
    if store is not None:
        entries = num(store.get("entries"))
        ck.add("store.entry", "caminhão", entries, bool(store.get("exists")) and (entries or 0) >= 1, "≥ 1",
               detail=f"v2 {store.get('v2')}, {store.get('lines')} linhas")
    elif res.get("complete"):
        ck.add("store.entry", "caminhão", None, None, "≥ 1")

    # Verdict.
    plugin_fail = any(c["result"] == FAIL and c["kind"] == "plugin" for c in ck.items)
    cond_fail = any(c["result"] == FAIL and c["kind"] == "condition" for c in ck.items)
    req_na = any(c["result"] == NA and c["required"] and c["kind"] == "plugin" for c in ck.items)
    if res.get("blockedReason") or get(res, "truck.switch.ok") is False:
        verdict = "BLOCKED"
    elif not res.get("complete"):
        verdict = "INCOMPLETE"
    elif res.get("smoke"):
        verdict = "SMOKE_OK"
    elif plugin_fail:
        verdict = "FAIL"
    elif req_na or cond_fail:
        verdict = "INCONCLUSIVE"
    else:
        verdict = "PASS"

    # Blocks: pass / fails / na.
    blocks = res.get("blocks") or {}
    for name, prefix in (("head", "cabeça"), ("soak", "soak"), ("config", "Alt+R"), ("pause", "pausa")):
        own = [c for c in ck.items if c["scope"].startswith(prefix)]
        if name == "soak":
            own = [c for c in ck.items if c["scope"] == "soak"]
        if isinstance(blocks.get(name), dict):
            blocks[name]["fails"] = sorted({c["id"] for c in own if c["result"] == FAIL and c["kind"] == "plugin"})
            blocks[name]["na"] = sorted({c["id"] for c in own if c["result"] == NA})
            blocks[name]["pass"] = not blocks[name]["fails"]

    def worst(vals, fn):
        vals = [v for v in vals if v is not None]
        return fn(vals) if vals else None

    cover_frac = inside
    row = {
        "key": res.get("key"), "verdict": verdict, "tier": res.get("tier", ""),
        "arms_expected": tsv_num(expected, 0), "arms_measured": tsv_num(lock_count, 0),
        "blade_len_err_pct": tsv_num(None if blade_err is None else 100 * blade_err),
        "lock_s": tsv_num(lock),
        "worst_tracked_pct": tsv_num(None if worst([m["worst_tb"] for m in metrics], min) is None
                                     else 100 * worst([m["worst_tb"] for m in metrics], min)),
        "worst_leak_ratio": tsv_num(worst([m["leak_ratio"] for m in metrics], max), 3),
        "worst_blade_cover_pct": tsv_num(None if worst([m["blade_cover"] for m in metrics], min) is None
                                         else 100 * worst([m["blade_cover"] for m in metrics], min)),
        "glass_cover_pct": tsv_num(None if cover_frac is None else 100 * cover_frac),
        "failed_checks": ",".join(sorted({c["id"] for c in ck.items if c["result"] == FAIL and c["kind"] == "plugin"})),
        "na_checks": str(len({(c["id"]) for c in ck.items if c["result"] == NA})),
    }

    # Evaluation written back into the truck's JSON (plan step 15 fields).
    res["verdict"] = verdict
    res["level"] = "TESTADO NO JOGO (automático)" if verdict in ("PASS", "FAIL", "INCONCLUSIVE", "SMOKE_OK") else "NÃO TESTADO"
    res["checks"] = ck.items
    res["arms"] = arms
    res["glass"] = {"w": g.get("w"), "h": g.get("h"), "bottom": g.get("bottom"), "dist": g.get("dist"),
                    "coverPct": None if inside is None else 100 * inside,
                    **{k: (None if v is None else 100 * v) for k, v in outs.items()}}
    res["cal"] = {"timeToLockS": None if lock is None or math.isinf(lock) else lock, "lockCriterion": measure.get("criterion"),
                  "applies": acc_delta(res, "atLoad", "end", "applies"),
                  "appliesAfterConverged": acc_delta(res, "atLoad", "end", "appliesAfterConverged"),
                  "countDrops": acc_delta(res, "atLoad", "end", "countDrops"),
                  "newSets": acc_delta(res, "atLoad", "end", "newSets"),
                  "newSetsAfterLock": acc_delta(res, "atLock", "end", "newSets"),
                  "storeHit": get(measure, "wiperCal.storeHit")}
    res["summary"] = row
    return row, ck.items


# --- Contact sheets --------------------------------------------------------------------------------------------------

def contact_sheet(run_dir: Path, res) -> Path | None:
    """fwd / left50 / right50 x (normal, Contact, GameGlass) of one truck, labelled, as trucks/<key>/sheet.jpg."""
    try:
        from PIL import Image, ImageDraw
    except ImportError:
        return None
    key = res.get("key")
    tdir = run_dir / "trucks" / key
    files = {}
    for s in as_list(get(res, "screens.shots")):
        files[(s.get("name"), s.get("view"))] = s.get("file")
    for v in as_list(res.get("glassViews")):
        files[(v.get("name"), "glass")] = v.get("shot")
    tiles = []
    for name in ("fwd", "left50", "right50"):
        for view in ("normal", "contact", "glass"):
            rel = files.get((name, view))
            path = tdir / rel if rel else None
            tiles.append((f"{name} {view}", path if path and path.is_file() else None))
    if not any(p for _, p in tiles):
        return None
    tw, th = 480, 270
    sheet = Image.new("RGB", (tw * 3, th * 3), (30, 30, 30))
    draw = ImageDraw.Draw(sheet)
    for i, (label, path) in enumerate(tiles):
        x, y = (i % 3) * tw, (i // 3) * th
        if path:
            im = Image.open(path).convert("RGB")
            im.thumbnail((tw, th))
            sheet.paste(im, (x, y))
        else:
            draw.text((x + 10, y + th // 2), "sem captura", fill=(160, 160, 160))
        draw.rectangle((x, y, x + 8 * len(label) + 10, y + 18), fill=(0, 0, 0))
        draw.text((x + 5, y + 3), label, fill=(255, 255, 0))
    out = tdir / "sheet.jpg"
    sheet.save(out, quality=85)
    return out


# --- Report ----------------------------------------------------------------------------------------------------------

PERCENT_CHECKS = ("track.", "drive.tracked", "wipe.bladeCover", "wipe.leakRatio", "glass.inside", "glass.out", "cfg.revertTracked",
                  "pause.windowWater", "cond.wiperMode", "arms.bladeLen")
UNITS = {"arms.sigmaS": " mm", "arms.pivotDrift": " mm", "cfg.harmlessPivots": " mm", "cfg.revertPivots": " mm", "cal.lock": " s",
         "drive.noneS": " s", "cost.gpu": " ms", "wipe.leakedPerS": "/s", "cond.parked": " km/h", "cost.fps": " fps"}


def fmt_check_value(c):
    v = c["value"]
    if isinstance(v, bool):
        return "sim" if v else "não"
    if isinstance(v, str):
        return v
    n = num(v)
    if n is None:
        return "n/a"
    if c["id"].startswith(PERCENT_CHECKS) and not math.isinf(n):
        return f"{100 * n:.1f} %".replace(".", ",")
    return br(n, 2) + UNITS.get(c["id"], "")


def trucks_word(n):
    return f"{n} caminhão" if n == 1 else f"{n} caminhões"


def write_markdown(run_dir: Path, run, rows, evaluated, pending, sheets, T):
    L = []
    run_id = run.get("runId", run_dir.name)
    L.append(f"# Matriz por caminhão — {run_id}")
    L.append("")
    L.append(f"Tier {run.get('tier', '?')}{' (smoke)' if run.get('smoke') else ''}, criada em {run.get('created', '?')}. "
             f"Nível: **TESTADO NO JOGO (automático)** para os caminhões avaliados; \"VALIDADO NO JOGO\" só depois da "
             f"revisão do usuário. Todos os números abaixo foram medidos no jogo pelo plugin e pelo script [obs].")
    L.append("")
    counts = {}
    for r in rows:
        counts[r["verdict"]] = counts.get(r["verdict"], 0) + 1
    L.append("Vereditos: " + (", ".join(f"{k} {v}" for k, v in sorted(counts.items())) or "nenhum") +
             (f"; pendentes {len(pending)}" if pending else "") + ".")
    L.append("")
    L.append("## Resumo")
    L.append("")
    L.append("| Caminhão | Tier | Veredito | Braços esp./med. [obs] | Erro palheta % [obs] | Trava s [obs] | "
             "Pior rastreio % [obs] | Pior vazamento [obs] | Pior cobertura palheta % [obs] | Vidro dentro % [obs] | Falhas |")
    L.append("|---|---|---|---|---|---|---|---|---|---|---|")
    for r in rows:
        def c(k):
            return r[k].replace(".", ",") if r[k] not in ("n/a", "inf") else ("∞" if r[k] == "inf" else "n/a")
        L.append(f"| {r['key']} | {r['tier']} | {r['verdict']} | {r['arms_expected']}/{r['arms_measured']} | "
                 f"{c('blade_len_err_pct')} | {c('lock_s')} | {c('worst_tracked_pct')} | {c('worst_leak_ratio')} | "
                 f"{c('worst_blade_cover_pct')} | {c('glass_cover_pct')} | {r['failed_checks'].replace(',', ', ') or '—'} |")
    if pending:
        L.append("")
        L.append("Pendentes (ainda não rodados): " + ", ".join(pending) + ".")
    L.append("")

    # Failures grouped by check: the plugin's, then the test conditions that were not met (no truck switch: nothing).
    measured_trucks = [(res, ck) for res, ck in evaluated if res.get("verdict") != "BLOCKED"]
    for title, kind, none_text in (("## Falhas por verificação", "plugin", "Nenhuma falha medida."),
                                   ("## Condições do teste não cumpridas", "condition", "Todas as condições cumpridas.")):
        L.append(title)
        L.append("")
        by_check = {}
        for res, checks in measured_trucks:
            for ch in checks:
                if ch["result"] == FAIL and ch["kind"] == kind:
                    by_check.setdefault(ch["id"], []).append((res["key"], ch))
        if not by_check:
            L.append(none_text)
            L.append("")
        for cid in sorted(by_check):
            items = by_check[cid]
            L.append(f"### {cid} — {DESC.get(cid, cid)} ({trucks_word(len({k for k, _ in items}))})")
            L.append("")
            for key, ch in items:
                extra = f" — {ch['detail']}" if ch["detail"] else ""
                L.append(f"- {key}, {ch['scope']}: {fmt_check_value(ch)} [obs] (limite {ch['limit']}){extra}")
            L.append("")

    # Blocked / incomplete.
    stopped = [(res, ck) for res, ck in evaluated if res.get("verdict") in ("BLOCKED", "INCOMPLETE")]
    if stopped:
        L.append("## Bloqueados e incompletos")
        L.append("")
        for res, _ in stopped:
            why = res.get("blockedReason") or res.get("error") or "sem motivo registrado"
            L.append(f"- {res['key']}: {res['verdict']} — {why}")
        L.append("")

    # Unmeasured checks.
    L.append("## Não medido (n/a)")
    L.append("")
    finished = [(res, ck) for res, ck in evaluated if res.get("verdict") in ("PASS", "FAIL", "INCONCLUSIVE")]
    na = {}
    for res, checks in finished:
        for ch in checks:
            if ch["result"] == NA:
                na.setdefault(ch["id"], set()).add(res["key"])
    missing = sorted({f for res, _ in finished for f in (res.get("missingFields") or [])})
    if missing:
        L.append("Campos ausentes no status do plugin: " + ", ".join(missing) + ".")
        L.append("")
    if not na:
        L.append("Todas as verificações foram medidas.")
    for cid in sorted(na):
        req = " (obrigatória: o caminhão fica INCONCLUSIVE)" if any(
            ch["required"] and ch["kind"] == "plugin" for res, cks in finished for ch in cks if ch["id"] == cid and ch["result"] == NA) else ""
        L.append(f"- {cid} — {DESC.get(cid, cid)}{req}: {', '.join(sorted(na[cid]))}")
    L.append("")

    # Smoke / switch details: the open risks of the cheat (telemetry re-sent? -k keeps the save's truck?).
    L.append("## Troca de caminhão")
    L.append("")
    for res, _ in evaluated:
        sw = get(res, "truck.switch") or {}
        state = f"ok em {br(sw.get('seconds'), 1)} s [obs]" if sw.get("ok") else f"falhou ({sw.get('reason') or 'sem registro'})"
        L.append(f"- {res['key']}: {state}, método {sw.get('method', '?')}, truck_reset {'sim' if sw.get('truckReset') else 'não'}; "
                 f"{sw.get('cheatLine') or 'sem linha CHEAT'}; {sw.get('configLine') or 'sem nova Truck configuration'}")
    for post in as_list(run.get("postRun")):
        sc = post.get("saveCheck") or {}
        state = "não verificado" if not sc.get("checked") else ("ok" if sc.get("ok") else "MUDOU")
        L.append(f"- Pós-run ({post.get('at')}): caminhão do save {state} — {sc.get('detail')} [{sc.get('save')}]")
        for f in as_list(post.get("files")):
            if f.get("changed"):
                L.append(f"- Pós-run: {f.get('file')} mudou desde o backup (restaurado: {'sim' if f.get('restored') else 'não'})")
    warns = sorted({w for res, _ in evaluated for w in (res.get("harnessWarnings") or [])} | set(run.get("harnessWarnings") or []))
    if warns:
        L.append("")
        L.append("Avisos do harness (comandos que o plugin não conhece):")
        for w in warns:
            L.append(f"- `{w}`")
    L.append("")

    # Contact sheets.
    L.append("## Capturas")
    L.append("")
    if not sheets:
        L.append("Nenhuma folha de capturas (sem capturas, ou Pillow ausente / --no-sheets).")
    for key, path in sheets:
        L.append(f"### {key}")
        L.append("")
        L.append(f"![{key}]({path.relative_to(run_dir).as_posix()})")
        L.append("")
    L.append("")
    L.append("## Limiares")
    L.append("")
    L.append("Valores iniciais do passo 14 do plano (rebasear no T1 antes do T2): " +
             ", ".join(f"{k} = {v}" for k, v in T.items()) + ".")
    (run_dir / "summary.md").write_text("\n".join(L) + "\n", encoding="utf-8")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("run_dir", type=Path)
    ap.add_argument("--thresholds", type=Path, help="JSON object overriding THRESHOLDS entries")
    ap.add_argument("--no-sheets", action="store_true", help="no contact sheets (Pillow not needed)")
    args = ap.parse_args()

    T = dict(THRESHOLDS)
    if args.thresholds:
        T.update(json.loads(args.thresholds.read_text(encoding="utf-8-sig")))
    run_dir = args.run_dir
    run_file = run_dir / "run.json"
    run = json.loads(run_file.read_text(encoding="utf-8-sig")) if run_file.is_file() else {}

    evaluated = []
    for f in sorted((run_dir / "trucks").glob("*.json")):
        try:
            res = json.loads(f.read_text(encoding="utf-8-sig"))
        except (OSError, ValueError) as e:
            print(f"{f.name}: unreadable ({e})", file=sys.stderr)
            continue
        if not isinstance(res, dict) or not res.get("key"):
            continue
        row, checks = evaluate(res, T)
        f.write_text(json.dumps(res, indent=2, ensure_ascii=False), encoding="utf-8")
        evaluated.append((res, checks))

    # Rows in the run's truck order, then any other evaluated truck.
    order = {k: i for i, k in enumerate(as_list(run.get("trucks")))}
    evaluated.sort(key=lambda rc: (order.get(rc[0]["key"], len(order)), rc[0]["key"]))
    rows = [res["summary"] for res, _ in evaluated]
    done = {r["key"] for r in rows}
    pending = [k for k in as_list(run.get("trucks")) if k not in done]

    with (run_dir / "summary.tsv").open("w", encoding="utf-8", newline="") as fh:
        wr = csv.writer(fh, delimiter="\t", lineterminator="\n")
        wr.writerow(SUMMARY_COLUMNS)
        for r in rows:
            wr.writerow([r[c] for c in SUMMARY_COLUMNS])

    sheets = []
    if not args.no_sheets:
        for res, _ in evaluated:
            p = contact_sheet(run_dir, res)
            if p:
                sheets.append((res["key"], p))
    write_markdown(run_dir, run, rows, evaluated, pending, sheets, T)
    verdicts = {}
    for r in rows:
        verdicts[r["verdict"]] = verdicts.get(r["verdict"], 0) + 1
    print(f"{len(rows)} trucks evaluated ({', '.join(f'{k} {v}' for k, v in sorted(verdicts.items())) or 'none'}), "
          f"{len(pending)} pending -> {run_dir / 'summary.tsv'}, {run_dir / 'summary.md'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
