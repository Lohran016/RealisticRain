# Lip debug-view pictures (look-shots `Lip`): where the lip rule acts on a windshield and how the glass leans elsewhere.
# Lip pixels: red = share (>0), green = 255 carried on / 188 found, not behind this glass / 108 none found (0.5 and 0.15 as the sRGB picture stores them), blue = shift / 5 cm.
# Other windshield glass: red 0, green 0, blue = lean / 0.30 (the rule starts at 0.30).
import sys, glob, os
import numpy as np
from PIL import Image

def stats(path):
    im = np.asarray(Image.open(path).convert('RGB')).astype(np.int32)
    h, w, _ = im.shape
    r, g, b = im[..., 0], im[..., 1], im[..., 2]
    # The view paints the windshield's glass only: the cab and the other panes are the plain picture's own pixels.
    plain = np.asarray(Image.open(path.replace('_lip.png', '.png')).convert('RGB')).astype(np.int32)
    painted = np.abs(im - plain).max(2) > 8
    lip = painted & (r > 0) & ((np.abs(g - 255) <= 1) | (np.abs(g - 188) <= 2) | (np.abs(g - 108) <= 2))
    # (a cab pixel can match by chance: lip pixels come in runs, so keep those with at least 3 lip neighbours in a 3x3)
    k = np.zeros_like(lip, dtype=np.int32)
    for dy in (-1, 0, 1):
        for dx in (-1, 0, 1):
            k += np.roll(np.roll(lip, dy, 0), dx, 1)
    lip &= k >= 4
    glass = painted & (r == 0) & (g == 0)
    n = int(lip.sum())
    out = {'w': w, 'h': h, 'lip': n, 'glass': int(glass.sum())}
    if n:
        ys, xs = np.nonzero(lip)
        out['carried'] = int((np.abs(g[lip] - 255) <= 1).sum()); out['found'] = int((np.abs(g[lip] - 128) <= 2).sum()); out['none'] = int((np.abs(g[lip] - 38) <= 2).sum())
        out['box'] = (int(xs.min()), int(ys.min()), int(xs.max()), int(ys.max()))
        out['shift_mm'] = (float(np.median(b[lip])) / 255 * 50, float(b[lip].max()) / 255 * 50)
        # how far below the glass's top edge of its column each lip pixel lies (px): the lip is the top of the glass
        anyglass = lip | glass
        top = np.where(anyglass.any(0), anyglass.argmax(0), -1)
        depth = ys - top[xs]
        out['below_top_px'] = (float(np.median(depth)), int(np.percentile(depth, 99)), int(depth.max()))
        # lip pixels with ordinary glass ABOVE them in the column (not at the top): the rule acting inside the glass
        above = np.cumsum(glass, 0)
        inside = above[ys, xs] > 12
        out['inside'] = int(inside.sum())
        if inside.any():
            out['inside_box'] = (int(xs[inside].min()), int(ys[inside].min()), int(xs[inside].max()), int(ys[inside].max()))
    if out['glass']:
        lean = b[glass] / 255 * 0.30
        out['lean'] = (float(np.percentile(lean, 50)), float(np.percentile(lean, 99)), float(np.percentile(lean, 99.9)), float((lean >= 0.295).mean()))
    return out

for pat in sys.argv[1:]:
    for p in sorted(glob.glob(pat)):
        s = stats(p)
        name = os.path.basename(p).replace('_lip.png', '')
        line = f"{name}: glass {s['glass']} px"
        if 'lean' in s: line += f", lean p50 {s['lean'][0]:.3f} p99 {s['lean'][1]:.3f} p99.9 {s['lean'][2]:.3f}"
        if s['lip']:
            line += (f" | lip {s['lip']} px: carried {100*s['carried']/s['lip']:.1f} %, found {100*s['found']/s['lip']:.1f} %, none {100*s['none']/s['lip']:.1f} %; "
                     f"shift median {s['shift_mm'][0]:.1f} max {s['shift_mm'][1]:.1f} mm; box {s['box']}; below the top median {s['below_top_px'][0]:.0f} p99 {s['below_top_px'][1]} max {s['below_top_px'][2]} px; "
                     f"inside the glass {s['inside']} px" + (f" box {s['inside_box']}" if s['inside'] else ''))
        else:
            line += ' | no lip pixels'
        print(line)
