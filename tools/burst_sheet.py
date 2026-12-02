# A sheet of burst frames: burst_sheet.py <out.jpg> <cols> <scale> <crop x0,y0,x1,y1 or -> <label>=<base>:<i0,i1,...> ...
# <base> is the burst's path without _NNN.png; times come from <base>_times.txt (seconds since the first picture).
import sys, os
from PIL import Image, ImageDraw
out, cols, scale, crop = sys.argv[1], int(sys.argv[2]), float(sys.argv[3]), sys.argv[4]
tiles = []
for spec in sys.argv[5:]:
    label, rest = spec.split('=', 1)
    base, idx = rest.rsplit(':', 1)
    times = {}
    tf = base + '_times.txt'
    if os.path.exists(tf):
        for l in open(tf):
            p = l.split()
            if len(p) >= 3: times[int(p[0])] = float(p[2])
    for i in [int(x) for x in idx.split(',')]:
        p = f'{base}_{i:03d}.png'
        if not os.path.exists(p): continue
        im = Image.open(p).convert('RGB')
        if crop != '-':
            im = im.crop(tuple(int(v) for v in crop.split(',')))
        im = im.resize((int(im.width * scale), int(im.height * scale)), Image.LANCZOS)
        d = ImageDraw.Draw(im)
        text = f'{label} #{i} {times.get(i, 0):.2f}s'
        d.rectangle((0, 0, 8 + 7 * len(text), 16), fill=(0, 0, 0))
        d.text((4, 2), text, fill=(255, 255, 0))
        tiles.append(im)
if not tiles: sys.exit('no tiles')
w, h = tiles[0].size
rows = (len(tiles) + cols - 1) // cols
sheet = Image.new('RGB', (w * cols, h * rows))
for k, im in enumerate(tiles): sheet.paste(im, ((k % cols) * w, (k // cols) * h))
sheet.save(out, quality=88)
print(out, sheet.size, len(tiles))
