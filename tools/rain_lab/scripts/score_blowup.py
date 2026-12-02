"""Blow-up score of rain_lab runs: how much of the picture the water sheet has thrown far off its place.

The runs use the background build/wipers_s112.png, a picture whose lower panels carry pure red and pure green masks. Water on the
windshield refracts the picture it covers by a few pixels at most, so the top panel (rows 120-360 of the 1080p shot, which holds
no red or green) stays free of those colours. When the sheet blows up (a depth or slope far past anything physical), its
refraction offsets reach hundreds of pixels and pull the lower panels' mask colours into the top panel.

The score of a shot is the share of pixels of the top panel (rows 120-360) that are pure red (r > 180, g < 80, b < 80) or pure
green (g > 180, r < 100, b < 100), in percent. A healthy shot scores 0.00. Any score above 0 means the offsets reached the masks.

Usage:  python -I score_blowup.py <lab output dir>...

Each <lab output dir> is a folder of scenario folders (the --out of rain_lab, or one <Quality>_<rate> folder that
run_matrix.ps1 wrote). Per scenario the script prints one line, the shots in time order:

    <dir> <scenario> <time s>:<score %> <time s>:<score %> ...

where <time s> is the shot's name without the leading t (t011.4.png is 011.4). Only the plain shots count: the debug views
(t011.4_height.png and the like) and the recording frames are skipped. The last line is the worst score of all the runs read.
The exit code is 1 when any score is above 0.
"""
import os
import sys

import numpy as np
from PIL import Image

ROWS = slice(120, 360)


def score(path):
    """Percent of the top panel's pixels that are pure red or pure green."""
    im = np.asarray(Image.open(path).convert("RGB")).astype(int)[ROWS]
    r, g, b = im[..., 0], im[..., 1], im[..., 2]
    return 100.0 * (((r > 180) & (g < 80) & (b < 80)) | ((g > 180) & (r < 100) & (b < 100))).mean()


def main(dirs):
    worst = (0.0, "", "")
    for d in dirs:
        if not os.path.isdir(d):
            print(f"{d}: not a folder")
            continue
        for sc in sorted(os.listdir(d)):
            p = os.path.join(d, sc)
            if not os.path.isdir(p):
                continue
            shots = sorted(f for f in os.listdir(p) if f.startswith("t") and f.endswith(".png") and "_" not in f)
            scores = [(s[1:-4], score(os.path.join(p, s))) for s in shots]
            print(d, sc, " ".join(f"{t}:{v:.2f}" for t, v in scores))
            for t, v in scores:
                if v > worst[0]:
                    worst = (v, sc, t)
    print(f"worst: {worst[0]:.2f}" + (f" ({worst[1]} at {worst[2]} s)" if worst[0] > 0 else ""))
    return 1 if worst[0] > 0 else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
