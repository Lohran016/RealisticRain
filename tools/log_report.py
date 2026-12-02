#!/usr/bin/env python3
"""A player's RealisticRainPlugin.log in one page: who and what (build, game, GPU, the modules and layers in the game, the game's
render settings, the settings changed), the session's timeline (scene depth, camera, truck, pauses, where the water went, anomalies,
hitches, warnings), the per-minute counts summed, and findings - the things in it worth a look, each with the lines that say so.

Reads the logs of any build: the per-minute diagnostics lines (2026-11-12 on: Frame times, Water, Frame structure, Plugin frames,
System) when they are there, the older lines (Performance, the raindrops hidden/no longer hidden, Camera projection) otherwise.

  python tools/log_report.py RealisticRainPlugin.log [--game game.log.txt] [--compare good.log] [--out report.txt]

--game     the game's game.log.txt: its render settings (uset r_* lines) when the plugin's log predates its own line of them
--compare  a log of a session that worked: the main numbers side by side
"""
from __future__ import annotations

import argparse
import re
import sys
from collections import Counter, OrderedDict
from dataclasses import dataclass, field

LINE = re.compile(r"^(\d{4}-\d\d-\d\d) (\d\d:\d\d:\d\d\.\d{3}) \[(\w+)\s*\] \[\s*(\d+)\] (.*)$")

# The render settings worth naming (the plugin's own line has them; a game.log has them as uset lines).
RENDER_KEYS = ["r_device", "r_mode_width", "r_mode_height", "r_fullscreen", "r_vsync", "r_scale_x", "r_scale_y", "r_aa", "r_dof",
               "r_ssao", "r_sunshafts", "r_deferred_mirrors", "r_mirror_scale_x", "r_mirror_scale_y", "r_multimon_mode",
               "r_interior_raindrops", "g_tobii", "g_trackir"]


@dataclass
class Log:
    path: str
    lines: list = field(default_factory=list)          # (time, level, text)
    identity: "OrderedDict[str, str]" = field(default_factory=OrderedDict)
    modules: list = field(default_factory=list)
    render: "OrderedDict[str, str]" = field(default_factory=OrderedDict)
    settings: str = ""
    reshade: list = field(default_factory=list)
    timeline: list = field(default_factory=list)       # (time, text)
    warnings: Counter = field(default_factory=Counter)
    first_warning: dict = field(default_factory=dict)
    water: Counter = field(default_factory=Counter)
    structure: Counter = field(default_factory=Counter)
    bb_fullscreen: list = field(default_factory=list)  # (per frame, after the UI per frame, frames)
    plugin_frames: Counter = field(default_factory=Counter)
    frame_times: list = field(default_factory=list)    # dicts
    perf: list = field(default_factory=list)           # dicts from Performance lines
    systems: list = field(default_factory=list)
    counts: Counter = field(default_factory=Counter)
    session_summary: list = field(default_factory=list)
    shaders: list = field(default_factory=list)        # (kind, DXBC digest, game, how it was known)
    water_faults: list = field(default_factory=list)   # (time, reason) of "Water that should be on the glass is not drawn"


def parse(path: str) -> Log:
    log = Log(path)
    with open(path, encoding="utf-8", errors="replace") as f:
        for raw in f:
            m = LINE.match(raw.rstrip("\r\n"))
            if not m:
                continue
            _, t, level, _, text = m.groups()
            log.lines.append((t, level, text))
            take(log, t, level, text)
    return log


def items(tail: str):
    """'label 12, other label 3' -> [(label, 12), ...]"""
    out = []
    for part in tail.split(","):
        part = part.strip()
        m = re.match(r"(.*?)\s+(\d+)$", part)
        if m:
            out.append((m.group(1).strip(), int(m.group(2))))
    return out


STRUCTURE_SECTIONS = ["water in ", "scene depth ready ", "the game's raindrops ", "user interface drawn over the picture "]


def take(log: Log, t: str, level: str, text: str) -> None:
    c = log.counts
    tl = log.timeline
    if level in ("WARN", "ERROR"):
        key = re.sub(r"\d+(\.\d+)?", "#", text)[:160]
        log.warnings[key] += 1
        log.first_warning.setdefault(key, (t, level, text))
    if m := re.match(r"RealisticRain plugin (\S+) \(built (.+?)\) starting", text):
        log.identity["plugin"] = f"{m.group(1)}, built {m.group(2)}"
        tl.append((t, "plugin starting"))
    elif text.startswith("Build: "):
        log.identity["build"] = text[7:]
    elif m := re.match(r"Game executable: .*\(file version (.+)\)", text):
        log.identity["game version"] = m.group(1)
    elif m := re.match(r"Game: (.+?) \(SDK id '([^']*)'.*multiplayer module (\S+)\)", text):
        log.identity["game"] = m.group(1)
    elif text.startswith("GPU: "):
        log.identity["GPU"] = text[5:]
    elif text.startswith("CPU: "):
        log.identity["CPU"] = re.sub(r"\s+", " ", text[5:])
    elif text.startswith("Game swapchain: "):
        log.identity["swap chain"] = text[16:]
    elif text.startswith("Module (") or text.startswith("Loaded module: "):
        log.modules.append(text)
    elif text.startswith("A dxgi.dll proxy is present"):
        log.identity["dxgi proxy"] = "yes (snowymoon or another)"
    elif text.startswith("ReShade"):
        log.reshade.append(text)
    elif m := re.match(r"Game render settings \([^)]*\):(.*)", text):
        for k, v in re.findall(r"(\w+)=(\S*)", m.group(1)):
            log.render[k] = v
    elif text.startswith("Settings: ") and "differ from the defaults" in text:
        log.settings = text[10:]
    elif text.startswith("Created default configuration"):
        log.settings = log.settings or "defaults (the configuration was created in this session)"
    elif text.startswith("Settings changed since the last such line"):
        tl.append((t, text))
    elif text.startswith("Scene depth: "):
        tl.append((t, text))
        log.identity.setdefault("_depths", "")
        size = text.split()[2] if len(text.split()) > 2 else "?"
        log.identity["_depths"] += (" -> " if log.identity["_depths"] else "") + size
    elif text.startswith("Scene depth switch") or text.startswith("Scene depth lost"):
        c["depth switch lines"] += 1
        tl.append((t, text[:220]))
    elif text.startswith("No scene depth identified"):
        c["no depth reports"] += 1
        tl.append((t, text[:200]))
    elif text.startswith("No separate pass before the HUD"):
        tl.append((t, "the water goes in before the HUD's first draw (no separate final pass)"))
    elif m := re.match(r"Camera: (-?\d+) -> (-?\d+) \((\w[\w ]*)\)", text):
        tl.append((t, f"camera {m.group(1)} -> {m.group(2)} ({m.group(3)})"))
    elif m := re.match(r"Truck configuration: id='([^']*)'", text):
        if m.group(1):
            tl.append((t, f"truck {m.group(1)}"))
    elif text in ("Game paused", "Game running"):
        tl.append((t, text))
    elif text.startswith("Water now drawn"):
        c["water point changes"] += 1
        tl.append((t, text))
    elif m := re.match(r"Diagnostics: (\w+) at", text):
        c["recording " + m.group(1)] += 1
        tl.append((t, text))
    elif text.startswith("Diagnostic pack written"):
        tl.append((t, text))
    elif m := re.match(r"Frame hitch: frame ([\d.]+) ms.*?(?:\((\d+) more since the last line\))?$", text):
        c["hitch lines"] += 1
        c["hitches"] += 1 + int(m.group(2) or 0)
    elif text.startswith("Slow plugin frame"):
        c["slow plugin frames"] += 1 + int((re.search(r"\((\d+) more", text) or [0, 0])[1])
    elif m := re.match(r"Performance: (\d+) fps.*?plugin GPU ([\d.]+) ms.*?CPU ([\d.]+) ms.*?scene ([^;]+);.*?water drawn: ([^;]+)", text):
        log.perf.append({"time": t, "fps": int(m.group(1)), "gpu": float(m.group(2)), "cpu": float(m.group(3)), "scene": m.group(4),
                         "water": m.group(5).strip()})
    elif m := re.match(r"Frame times in (\d+) frames: average ([\d.]+) ms \((\d+) fps\), the 1 % slowest from ([\d.]+) ms, the worst ([\d.]+) ms; "
                       r"over 33 ms (\d+), over 50 ms (\d+), over 100 ms (\d+); the plugin a frame: CPU ([\d.]+) ms \(at most ([\d.]+)\), "
                       r"GPU ([\d.]+) ms; the game's thread waited in Present ([\d.]+) ms", text):
        g = m.groups()
        log.frame_times.append({"time": t, "frames": int(g[0]), "avg": float(g[1]), "fps": int(g[2]), "p99": float(g[3]), "worst": float(g[4]),
                                "o33": int(g[5]), "o50": int(g[6]), "o100": int(g[7]), "cpu": float(g[8]), "cpu_max": float(g[9]),
                                "gpu": float(g[10]), "wait": float(g[11])})
    elif m := re.match(r"Water in (\d+) frames:(.*)", text):
        c["water frames"] += int(m.group(1))
        for label, n in items(m.group(2)):
            log.water[label] += n
    elif m := re.match(r"Frame structure in (\d+) frames:(.*)", text):
        c["structure frames"] += int(m.group(1))
        body = m.group(2)
        fs = re.search(r"full-screen draws into the back buffer ([\d.]+) a frame \(([\d.]+) after", body)
        if fs:
            log.bb_fullscreen.append((float(fs.group(1)), float(fs.group(2)), int(m.group(1))))
            body = body[:fs.start()]
        section = ""
        for label, n in items(body):
            for s in STRUCTURE_SECTIONS:
                if label.startswith(s):
                    section, label = s.strip(), label[len(s):]
                    break
            log.structure[f"{section}: {label}"] += n
    elif m := re.match(r"Plugin frames in (\d+) frames: (.*)", text):
        c["plugin frames"] += int(m.group(1))
        for label, n in items(m.group(2).replace("(", ",").replace(")", "")):
            log.plugin_frames[label] += n
    elif text.startswith("System: "):
        log.systems.append((t, text[8:]))
    elif text.startswith("Power: "):
        tl.append((t, text))
    elif text.startswith("Video memory over budget"):
        c["vram over budget"] += 1
        tl.append((t, text[:160]))
    elif m := re.match(r"Constants: the first .*\(([\d.]+) MB/s\)", text):
        log.identity["constants read"] = f"{m.group(1)} MB/s"
    elif text.startswith("Constants shadow on"):
        tl.append((t, "constants shadow on"))
    elif text.startswith("The game's raindrops on its glass are hidden"):
        c["drops hidden lines"] += 1
    elif text.startswith("The game's raindrops on its glass are no longer hidden"):
        c["drops shown lines"] += 1
        c["drops shown changes"] += 1 + int((re.search(r"\((\d+) more", text) or [0, 0])[1])
    elif text.startswith("Camera projection: "):
        c["projection lines"] += 1
    elif text.startswith("Projection unknown"):
        c["projection unknown lines"] += 1
    elif text.startswith("Water not drawn"):
        c["water not drawn lines"] += 1
        tl.append((t, text[:200]))
    elif m := re.match(r"Graphics calls in (\d+) frames: the game's (\d+) \(draws (\d+)\).*?on other contexts (\d+) \(draws (\d+)\)", text):
        c["calls frames"] += int(m.group(1))
        c["followed draws"] += int(m.group(3))
        c["other draws"] += int(m.group(5))
        dev = re.search(r"other: immediate context \S+ of another device \S+ \(feature level (0x[0-9a-f]+)[^)]*\), Draw at (\S+)", text)
        if dev:
            log.identity["_other device"] = f"feature level {dev.group(1)}, Draw at {dev.group(2).rstrip(',;')}"
    elif text.startswith("The game draws on another device"):
        c["device look"] += 1
        if "known by its content" in text:
            c["device look by shader"] += 1
        tl.append((t, text[:220]))
    # ---- 2026-11-15: no silent failure (Plugin::UpdateWaterFault) and the game's shaders by their content (hooks/shader_hooks.cpp)
    elif m := re.match(r"Water that should be on the glass is not drawn \(([^;]+);", text):
        log.water_faults.append((t, m.group(1)))
        tl.append((t, "WATER MISSING, said by the plugin: " + m.group(1)))
    elif text.startswith("Water drawn again"):
        c["water back lines"] += 1
        tl.append((t, "water drawn again"))
    elif text.startswith("Water notice shown to the player"):
        c["water notices"] += 1
        tl.append((t, text))
    elif m := re.match(r"The game's (\w+) shader learnt from the frame's structure: DXBC digest ([0-9a-f]{32}) \(game '([^']*)'", text):
        log.shaders.append((m.group(1), m.group(2), m.group(3), "learnt in this session"))
    elif m := re.match(r"A shader known to be the game's \((\w+), DXBC digest ([0-9a-f]{32})\) was made on device (\S+?):", text):
        log.shaders.append((m.group(1), m.group(2), "", "known as it was made, on device " + m.group(3)))
    elif "shader, shown by the frame's structure, has no identity" in text:
        c["shader without identity"] += 1
    elif text.startswith("Shader hook in "):
        c["shader hook"] += 1
    elif m := re.match(r"Game shaders: .*raindrop draws the frame's structure recognised: (\d+), (\d+) of them already told by their shader's digest, "
                       r"(\d+) with a shader of no known identity", text):
        c["drop draws by structure"] += int(m.group(1))
        c["drop draws by digest"] += int(m.group(2))
        c["drop draws no identity"] += int(m.group(3))
    elif "moved to the game's device" in text or "not recognised" in text:
        tl.append((t, text[:220]))
    # ---- 2026-11-15: states the report did not name (the design notes 4.4)
    elif text.startswith("The game seems to draw the picture as"):
        c["multi-view warning"] += 1
        log.identity.setdefault("_multi-view", text[:200])
    elif text.startswith("The game's picture is multisampled"):
        c["msaa"] += 1
        log.identity.setdefault("_msaa", text[:120])
    elif text.startswith("No render target view of the game's picture"):
        c["no rtv"] += 1
        log.identity.setdefault("_no rtv", text[:140])
    elif "weather reading disabled" in text or text.startswith("Environment field signatures"):
        c["weather unread"] += 1
        log.identity.setdefault("_weather unread", text[:160])
    elif text.startswith("Camera type signatures:") or text.startswith("Vehicle rain signature:") or text.startswith("Weather set signature:")             or text.startswith("Console executor signature:"):
        c["signature warnings"] += 1
        log.identity["_signatures"] = (log.identity.get("_signatures", "") + " | " + text[:110]).strip(" |")
    elif text.startswith("Session summary"):
        log.session_summary.append(text)
    elif text.startswith("Shutting down"):
        tl.append((t, "shutting down"))
    elif text.startswith("Exception") or "disabled for this session" in text:
        tl.append((t, text[:200]))


def pct(n: int, total: int) -> str:
    return f"{100.0 * n / total:.1f} %" if total else "-"


def findings(log: Log) -> list:
    f = []
    c = log.counts
    wf = c["water frames"]
    if wf:
        drawn = log.water["drawn before the HUD"] + log.water["drawn at Present"]
        faults = sum(log.water[k] for k in ("no scene depth that frame", "camera projection unknown", "no picture to draw on", "nothing to draw",
                                             "before the HUD only, and no HUD drawn"))
        if faults > 0.02 * wf:
            f.append(f"Water missing for a fault in {faults} of {wf} frames ({pct(faults, wf)}): " +
                     ", ".join(f"{k} {log.water[k]}" for k in ("no scene depth that frame", "camera projection unknown", "no picture to draw on",
                                                               "nothing to draw", "before the HUD only, and no HUD drawn") if log.water[k]))
        if log.water["drawn at Present"] > 0.05 * max(drawn, 1):
            f.append(f"Water drawn at Present in {log.water['drawn at Present']} frames: over the HUD (no point in the frame before it)")
    if c["plugin frames"] and log.plugin_frames:
        skipped = {k: v for k, v in log.plugin_frames.items() if k not in ("the water's work in all",) and not k.startswith("the water's work in")}
        if skipped:
            f.append("Frames without the water's work: " + ", ".join(f"{k} {v}" for k, v in skipped.items()))
    sw = log.structure.get("scene depth ready: copied again after that", 0) + log.structure.get("scene depth ready: cleared again after that", 0)
    if sw:
        f.append(f"The scene depth was copied or cleared again after the plugin took it ({sw} times): another layer works on it "
                 "(ReShade's depth add-on, a post-processing mod)")
    if any(after > 0.05 for _, after, _ in log.bb_fullscreen):
        f.append("Full-screen draws into the back buffer after the user interface: a layer's effects drawn over the finished picture "
                 "(ReShade or an overlay)")
    off = log.structure.get("the game's raindrops: their shader on another depth than the scene's", 0)
    if off:
        f.append(f"The game's raindrop shader drawn on another depth than the one taken for the scene's in {off} frames: the scene depth "
                 "taken wrong")
    changes = log.structure.get("the game's raindrops: hidden/shown changes", 0) or c["drops shown changes"]
    if changes >= 10:
        f.append(f"The game's raindrops hidden and shown {changes} times: they flicker (the drop pass recognised in some frames only)")
    if c["depth switch lines"] or log.structure.get("scene depth ready: scene depth switches", 0):
        f.append(f"Scene depth switches or losses: {c['depth switch lines']} lines (see the timeline)")
    depths = log.identity.get("_depths", "")
    if depths.count("->") >= 2 or (depths.count("->") == 1 and depths.split(" -> ")[0] == depths.split(" -> ")[-1]):
        f.append(f"The scene depth taken settled on several buffers in turn: {depths} (a menu's depth first is normal; a back-and-forth while "
                 "driving is not)")
    if c["no depth reports"]:
        f.append(f"'No scene depth identified' reported {c['no depth reports']} times")
    if c["projection unknown lines"] > 3:
        f.append(f"'Projection unknown' {c['projection unknown lines']} times: the camera's matrix was not found for a while")
    if c["projection lines"] > 40:
        f.append(f"{c['projection lines']} 'Camera projection' lines: the field of view read flips between cameras")
    if log.frame_times:
        ft = log.frame_times
        frames = sum(x["frames"] for x in ft)
        avg = sum(x["avg"] * x["frames"] for x in ft) / max(frames, 1)
        cpu = sum(x["cpu"] * x["frames"] for x in ft) / max(frames, 1)
        gpu = sum(x["gpu"] * x["frames"] for x in ft) / max(frames, 1)
        wait = sum(x["wait"] * x["frames"] for x in ft) / max(frames, 1)
        if avg > 0 and (cpu + gpu) > 0.25 * avg:
            f.append(f"The plugin's share of the frame is large: CPU {cpu:.2f} + GPU {gpu:.2f} ms of {avg:.1f} ms on average")
        slow = sum(x["o50"] for x in ft)
        if slow > 0.01 * frames:
            f.append(f"Frames over 50 ms: {slow} of {frames} ({pct(slow, frames)})")
        f.append(f"Pace: the game's thread waited {wait:.1f} ms in Present of {avg:.1f} ms a frame - "
                 + ("the GPU, v-sync or a frame limiter sets the pace" if avg and wait > 0.5 * avg else "the CPU's work sets the pace"))
    elif log.perf:
        lo = min(p["fps"] for p in log.perf)
        f.append(f"Performance lines: {min(p['fps'] for p in log.perf)}-{max(p['fps'] for p in log.perf)} fps, plugin GPU up to "
                 f"{max(p['gpu'] for p in log.perf):.2f} ms" + (" (a low of {} fps)".format(lo) if lo < 30 else ""))
    if c["hitches"]:
        f.append(f"Hitches: {c['hitches']} (frames far longer than usual)")
    if c["vram over budget"]:
        f.append("Video memory over budget: textures moved to system memory, frames stall")
    if c["calls frames"] and c["other draws"] > 4 * max(c["followed draws"], 1) and c["other draws"] > 30 * c["calls frames"]:
        per_other = c["other draws"] / c["calls frames"]
        per_followed = c["followed draws"] / c["calls frames"]
        built = log.identity.get("plugin", "")
        old = re.search(r"built (\w{3}) +(\d+) (\d{4}) (\d\d):(\d\d)", built)
        before_fix = bool(old) and (old.group(1), int(old.group(2)), old.group(3)) == ("Nov", 11, "2026") and int(old.group(4)) * 60 + int(old.group(5)) < 11 * 60
        before_fix = before_fix or (bool(old) and old.group(1) == "Nov" and old.group(3) == "2026" and int(old.group(2)) < 11)
        f.append(f"Two devices: the game draws on another device's context ({per_other:.0f} draws a frame, "
                 f"{log.identity.get('_other device', '?')}) while the followed one, the swap chain's, has {per_followed:.0f} - a frame layer "
                 "presents through a device of its own (NVIDIA Smooth Motion or another frame generation; ReShade may draw on it)"
                 + (". This build predates the move to the game's device (2026-11-11 ~11:00): it cannot draw water here" if before_fix else "")
                 + ("" if c["device look"] or before_fix else ". No 'draws on another device' line: the look never ran (the 2026-11-12 fix: "
                                                                "a layer's draws on the followed context held it back)"))
    if log.water_faults:
        reasons = Counter(r for _, r in log.water_faults)
        f.append(f"The plugin itself said the water was missing {len(log.water_faults)} time(s), first at {log.water_faults[0][0]}: "
                 + "; ".join(f"{r} x{n}" for r, n in reasons.most_common())
                 + f" - drawn again {c['water back lines']} time(s), the player told on the screen {c['water notices']} time(s)")
    if log.shaders:
        seen = OrderedDict()
        for kind, digest, game, how in log.shaders:
            seen.setdefault((kind, digest), (game, how))
        f.append("The game's shaders by their content: " + "; ".join(f"{kind} {digest}" + (f" ({game})" if game else "") + f", {how}"
                                                                      for (kind, digest), (game, how) in seen.items())
                 + (" - a digest LEARNT in a session is not in the built-in table yet: add it (src/simulation/shader_identity.cpp), with the "
                    "game version" if any("learnt" in how for _, how in seen.values()) else ""))
    if c["shader without identity"] or c["drop draws no identity"]:
        f.append(f"The game's raindrop shader had no identity ({c['drop draws no identity']} of {c['drop draws by structure']} raindrop draws): it "
                 "was made before the plugin's shader hook went in, or not through Direct3D's own function - it cannot be told by content here")
    if c["device look by shader"]:
        f.append("Two devices, told by the game's own shader: the raindrop shader was bound on another device's context than the followed one")
    if c["multi-view warning"]:
        f.append("Several views side by side were not recognised as such: " + log.identity.get("_multi-view", ""))
    if c["msaa"]:
        f.append("No water by design here: " + log.identity.get("_msaa", "") + " (r_msaa in the game's config)")
    if c["no rtv"]:
        f.append("The picture could not be drawn on: " + log.identity.get("_no rtv", ""))
    if c["weather unread"]:
        f.append("The game's weather cannot be read in this game version (" + log.identity.get("_weather unread", "") + "): the rain on the "
                 "glass follows the panel's manual intensity in any weather, and the engine's glass panes are not read either")
    if c["signature warnings"]:
        f.append("Other game-memory signatures that failed (a game version the plugin does not know): " + log.identity.get("_signatures", ""))
    hidden = log.structure.get("the game's raindrops: hidden", 0)
    if wf and hidden and log.counts.get("water frames", 0):
        drawn_frames = log.water["drawn before the HUD"] + log.water["drawn at Present"]
        if hidden > 2 * max(drawn_frames, 1) and hidden > 600:
            f.append(f"The game's own raindrops were left out in {hidden} frames while the plugin's water was drawn in {drawn_frames}: a glass "
                     "kept dry in the rain (builds before 2026-11-15 20:00 did that whenever their water could not be drawn)")
    reshade_module = next((m for m in log.modules if "this is ReShade" in m), None)
    if log.reshade or reshade_module:
        f.append("ReShade is loaded: " + (log.reshade[0] if log.reshade else reshade_module)[:200])
    if "feature level 0xb000" in log.identity.get("GPU", ""):
        f.append("The swap chain's device is at feature level 11.0 (0xb000; the game's own is 11.1): it is another layer's device "
                 "(a frame-generation layer, ReShade or a proxy) - the setup of earlier no-water reports")
    if log.perf and all("projection unknown" in p["scene"] for p in log.perf):
        f.append("The camera's projection was never found: no water was drawn in the whole session "
                 f"({c['water not drawn lines']} 'Water not drawn' lines)")
    elif c["water not drawn lines"]:
        f.append(f"'Water not drawn' {c['water not drawn lines']} times (no scene depth or projection for a while)")
    if log.render.get("r_device") not in (None, "", "dx11", "\"\""):
        f.append(f"r_device={log.render.get('r_device')}: the plugin supports the Direct3D 11 renderer only")
    for k, v in log.counts.items():
        if k.startswith("recording "):
            f.append(f"Automatic recordings: {k[10:]} x{v} (RealisticRainDiagnostics)")
    if log.warnings:
        f.append(f"{sum(log.warnings.values())} warnings/errors of {len(log.warnings)} kinds (listed below)")
    return f


def render_from_game_log(path: str) -> "OrderedDict[str, str]":
    out = OrderedDict()
    with open(path, encoding="utf-8", errors="replace") as f:
        text = f.read()
    for k in RENDER_KEYS:
        m = re.findall(r'uset ' + re.escape(k) + r' "([^"]*)"', text)
        if m:
            out[k] = m[-1]
    return out


def report(log: Log, game_log: str | None) -> str:
    out = []
    w = out.append
    w(f"=== {log.path}")
    w(f"{len(log.lines)} lines, {log.lines[0][0] if log.lines else '?'} to {log.lines[-1][0] if log.lines else '?'}")
    w("")
    w("--- identity")
    for k, v in log.identity.items():
        if k.startswith("_"):
            continue
        w(f"  {k}: {v}")
    if log.identity.get("_depths"):
        w(f"  scene depths settled on: {log.identity['_depths']}")
    if game_log and not log.render:
        log.render = render_from_game_log(game_log)
    w("--- the game's render settings" + ("" if log.render else ": not in this log (pass --game game.log.txt)"))
    if log.render:
        w("  " + " ".join(f"{k}={v}" for k, v in log.render.items()))
    w(f"--- plugin settings: {log.settings or 'not in this log'}")
    if log.reshade:
        w("--- ReShade")
        for r in log.reshade:
            w("  " + r[:300])
    w("--- modules in the game's folder and graphics layers")
    for m in log.modules:
        w("  " + m[:200])
    w("")
    w("--- findings")
    for x in findings(log) or ["nothing unusual found"]:
        w("  * " + x)
    w("")
    if log.water:
        total = log.counts["water frames"]
        w(f"--- water, {total} frames")
        for k, v in log.water.most_common():
            w(f"  {v:>8}  {pct(v, total):>7}  {k}")
    if log.structure:
        total = log.counts["structure frames"]
        w(f"--- frame structure, {total} frames")
        for k, v in log.structure.most_common():
            w(f"  {v:>8}  {pct(v, total):>7}  {k}")
        if log.bb_fullscreen:
            frames = sum(n for _, _, n in log.bb_fullscreen)
            per = sum(a * n for a, _, n in log.bb_fullscreen) / max(frames, 1)
            after = sum(b * n for _, b, n in log.bb_fullscreen) / max(frames, 1)
            w(f"  full-screen draws into the back buffer {per:.2f} a frame, {after:.2f} after the user interface's first draw")
    if log.frame_times:
        w("--- frame times, by minute")
        for x in log.frame_times:
            w(f"  {x['time']}  {x['fps']:>4} fps  1% {x['p99']:>6.1f} ms  worst {x['worst']:>7.1f}  >50 ms {x['o50']:>4}  plugin CPU {x['cpu']:.2f} "
              f"GPU {x['gpu']:.2f}  Present wait {x['wait']:.1f}")
    elif log.perf:
        w("--- performance lines")
        for p in log.perf:
            w(f"  {p['time']}  {p['fps']:>4} fps  plugin GPU {p['gpu']:.2f} CPU {p['cpu']:.2f}  scene {p['scene']}  water {p['water']}")
    if log.systems:
        w("--- system (last)")
        w("  " + log.systems[-1][1])
    if log.session_summary:
        w("--- session summary")
        for s in log.session_summary:
            w("  " + s[:400])
    w("")
    w("--- timeline (lines of one kind in a row shown once, with their number and the last one's time)")
    i = 0
    tlist = log.timeline
    while i < len(tlist):
        t, text = tlist[i]
        kind = re.sub(r"\d+(\.\d+)?", "#", text)
        j = i
        while j + 1 < len(tlist) and re.sub(r"\d+(\.\d+)?", "#", tlist[j + 1][1]) == kind:
            j += 1
        w(f"  {t}  {text}" + (f"   [x{j - i + 1}, the last at {tlist[j][0]}]" if j > i else ""))
        i = j + 1
    if log.warnings:
        w("")
        w("--- warnings and errors (count, first seen)")
        for key, n in log.warnings.most_common(30):
            t, level, text = log.first_warning[key]
            w(f"  {n:>5}x  {t} {level}: {text[:240]}")
    return "\n".join(out)


def metrics(log: Log) -> "OrderedDict[str, str]":
    m = OrderedDict()
    m["build"] = log.identity.get("build", log.identity.get("plugin", "?"))[:60]
    m["GPU"] = log.identity.get("GPU", "?")[:60]
    if log.frame_times:
        frames = sum(x["frames"] for x in log.frame_times)
        m["fps (average)"] = f"{1000.0 / (sum(x['avg'] * x['frames'] for x in log.frame_times) / max(frames, 1)):.0f}"
        m["plugin CPU / GPU ms"] = (f"{sum(x['cpu'] * x['frames'] for x in log.frame_times) / max(frames, 1):.2f} / "
                                    f"{sum(x['gpu'] * x['frames'] for x in log.frame_times) / max(frames, 1):.2f}")
        m["frames over 50 ms"] = str(sum(x["o50"] for x in log.frame_times))
    elif log.perf:
        m["fps (performance lines)"] = f"{min(p['fps'] for p in log.perf)}-{max(p['fps'] for p in log.perf)}"
        m["plugin CPU / GPU ms"] = f"{max(p['cpu'] for p in log.perf):.2f} / {max(p['gpu'] for p in log.perf):.2f} (max)"
    wf = log.counts["water frames"]
    if wf:
        drawn = log.water["drawn before the HUD"] + log.water["drawn at Present"]
        faults = sum(log.water[k] for k in ("no scene depth that frame", "camera projection unknown", "no picture to draw on", "nothing to draw",
                                             "before the HUD only, and no HUD drawn"))
        m["water drawn (all frames)"] = pct(drawn, wf)
        m["water drawn when it could be"] = pct(drawn, drawn + faults)
    m["hitches"] = str(log.counts["hitches"])
    m["scene depth switch lines"] = str(log.counts["depth switch lines"])
    m["drops hidden/shown changes"] = str(log.structure.get("the game's raindrops: hidden/shown changes", 0) or log.counts["drops shown changes"])
    m["warnings/errors"] = str(sum(log.warnings.values()))
    return m


def compare(a: Log, b: Log) -> str:
    ma, mb = metrics(a), metrics(b)
    keys = list(OrderedDict.fromkeys(list(ma) + list(mb)))
    width = max(len(k) for k in keys)
    out = [f"=== compared: {a.path}  vs  {b.path}"]
    for k in keys:
        out.append(f"  {k:<{width}}  {ma.get(k, '-'):<40}  {mb.get(k, '-')}")
    ra, rb = a.render, b.render
    if ra and rb:
        diff = [k for k in OrderedDict.fromkeys(list(ra) + list(rb)) if ra.get(k) != rb.get(k)]
        out.append("  render settings that differ: " + (", ".join(f"{k} {ra.get(k, '-')} vs {rb.get(k, '-')}" for k in diff) if diff else "none"))
    elif ra or rb:
        out.append("  render settings: only in the " + ("first" if ra else "second") + " log (pass --game for the other's game.log.txt)")
    return "\n".join(out)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("log")
    ap.add_argument("--game", help="the game's game.log.txt (its render settings)")
    ap.add_argument("--compare", help="a log of a session that worked")
    ap.add_argument("--out", help="write the report here instead of the screen")
    args = ap.parse_args()
    log = parse(args.log)
    text = report(log, args.game)
    if args.compare:
        text += "\n\n" + compare(log, parse(args.compare))
    if args.out:
        with open(args.out, "w", encoding="utf-8") as f:
            f.write(text + "\n")
    else:
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
        print(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
