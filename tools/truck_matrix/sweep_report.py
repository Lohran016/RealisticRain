"""Contact sheets and a table for a glass sweep run of trucks_matrix.ps1 (-Sweep).

usage: python sweep_report.py <run folder>

Per truck (trucks/<key>.json with a 'sweep' entry):
  sweep/<key>.png  one row per head pose (picture, GameGlass, Mask, Depth), then the two pictures with the wipers on
and for the run:
  sweep/summary.md  per truck: the switch, the panes the plugin measured, water drawn off the game's glass per pose
                    (Mask red where GameGlass has no glass), and the wiper tracking line

'Water off glass' is the share of the Mask view's water pixels (red) where the GameGlass view shows no glass (black):
water on the dashboard, a pillar or a screen. Both views are full-screen captures of the same pose a second apart.
"""
import json
import os
import re
import sys

try:
    import numpy as np
    from PIL import Image, ImageDraw
except ImportError:  # the table still works without the images
    np = None
    Image = None

TILE = (384, 216)


def load(path):
    if Image is None or not os.path.exists(path):
        return None
    try:
        return Image.open(path).convert('RGB')
    except OSError:
        return None


def water_off_glass(mask_img, glass_img):
    """Share of the Mask view's water pixels where GameGlass shows no glass (None when not measurable)."""
    if np is None or mask_img is None or glass_img is None or mask_img.size != glass_img.size:
        return None
    m = np.asarray(mask_img).astype(int)
    g = np.asarray(glass_img).astype(int)
    water = (m[..., 0] > 200) & (m[..., 1] < 60) & (m[..., 2] < 60)
    h = water.shape[0]
    water[: int(h * 0.04)] = False  # the overlay text at the top
    no_glass = (g[..., 0] < 20) & (g[..., 1] < 20) & (g[..., 2] < 20)
    n = int(water.sum())
    if n < 200:
        return 0.0
    return float((water & no_glass).sum()) / n


def arm_seen(track):
    """'seen-game -0.88 deg (sd 2.19)' per arm from the wiper line."""
    if not track:
        return ''
    found = re.findall(r'a(\d) game (\d+)% tracked (\d+)%.*?seen-game ([-+0-9.]+) deg \(sd ([0-9.]+)\)', track)
    return ', '.join(f'a{a} game {g}% tracked {t}% seen {m} sd {sd}' for a, g, t, m, sd in found) or track[:80]


def main(run_dir):
    trucks_dir = os.path.join(run_dir, 'trucks')
    out_dir = os.path.join(run_dir, 'sweep')
    os.makedirs(out_dir, exist_ok=True)
    rows = []
    for name in sorted(os.listdir(trucks_dir)) if os.path.isdir(trucks_dir) else []:
        if not name.endswith('.json'):
            continue
        key = name[:-5]
        try:
            res = json.load(open(os.path.join(trucks_dir, name), encoding='utf-8-sig'))
        except (OSError, ValueError):
            continue
        sw = res.get('sweep') or {}
        truck_dir = os.path.join(trucks_dir, key)
        poses = sw.get('poses') or []
        sheet_rows = []
        off = {}
        for pose in poses:
            shots = pose.get('shots') or {}
            imgs = [load(os.path.join(truck_dir, shots.get(k, '').replace('/', os.sep))) for k in ('normal', 'GameGlass', 'Mask', 'Depth')]
            off[pose.get('name')] = water_off_glass(imgs[2], imgs[1])
            sheet_rows.append((pose.get('name'), imgs))
        wip = sw.get('wipers') or {}
        wimgs = [load(os.path.join(truck_dir, f.replace('/', os.sep))) for f in (wip.get('shots') or [])]
        if Image is not None and sheet_rows:
            cols = 4
            sheet = Image.new('RGB', (TILE[0] * cols, TILE[1] * (len(sheet_rows) + 1) + 20), (20, 20, 20))
            d = ImageDraw.Draw(sheet)
            d.text((6, 4), f"{key}  {res.get('truck', {}).get('model')} {res.get('truck', {}).get('cabin')}", fill=(255, 255, 255))
            for r, (pname, imgs) in enumerate(sheet_rows):
                for c, im in enumerate(imgs):
                    if im is not None:
                        sheet.paste(im.resize(TILE), (c * TILE[0], 20 + r * TILE[1]))
                o = off.get(pname)
                d.text((6, 24 + r * TILE[1]), f"{pname}" + (f"  water off glass {o * 100:.1f}%" if o is not None else ''), fill=(255, 255, 0))
            for c, im in enumerate(wimgs[:4]):
                if im is not None:
                    sheet.paste(im.resize(TILE), (c * TILE[0], 20 + len(sheet_rows) * TILE[1]))
            d.text((6, 24 + len(sheet_rows) * TILE[1]), 'wipers fast', fill=(255, 255, 0))
            sheet.save(os.path.join(out_dir, f'{key}.png'))
        fwd = next((p for p in poses if p.get('name') == 'fwd'), {})
        glass = str(fwd.get('glass') or '')
        rows.append({
            'key': key,
            'model': f"{res.get('truck', {}).get('model')} {res.get('truck', {}).get('cabin')}",
            'switch': 'ok' if (res.get('truck', {}).get('switch') or {}).get('ok') else (res.get('blockedReason') or res.get('error') or 'n/a'),
            'panes': glass,
            'roof': 'yes' if 'roof' in ' '.join(str(p.get('glass') or '') for p in poses) else 'no',
            'off': ' '.join(f"{k} {v * 100:.1f}%" for k, v in off.items() if v is not None and v >= 0.005) or '-',
            'wipers': arm_seen(wip.get('track')),
            'drive': wip.get('drive') or '',
        })
    with open(os.path.join(out_dir, 'summary.md'), 'w', encoding='utf-8') as f:
        f.write('| truck | model | switch | roof window | water off glass (>= 0.5 %) | wipers | drive | panes (forward) |\n')
        f.write('|---|---|---|---|---|---|---|---|\n')
        for r in rows:
            f.write(f"| {r['key']} | {r['model']} | {r['switch']} | {r['roof']} | {r['off']} | {r['wipers']} | {r['drive']} | {r['panes']} |\n")
    print(f'{len(rows)} trucks -> {out_dir}')


if __name__ == '__main__':
    main(sys.argv[1])
