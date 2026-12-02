# The first stroke of a vehicle with no stored arms, before and after: two rows of burst frames (Water view) at like times
# since the burst began. fig_first_stroke.py <out.jpg> <before base> <i,i,i,i> <after base> <i,i,i,i> [crop x0,y0,x1,y1]
import os
import sys

from PIL import Image, ImageDraw, ImageFont

out, bbase, bidx, abase, aidx = sys.argv[1:6]
crop = tuple(int(v) for v in sys.argv[6].split(',')) if len(sys.argv) > 6 else None


def times(base):
    t = {}
    for l in open(base + '_times.txt'):
        p = l.split()
        if len(p) >= 3:
            t[int(p[0])] = float(p[2])
    return t


def font(size):
    for name in ('arialbd.ttf', 'arial.ttf'):
        try:
            return ImageFont.truetype(name, size)
        except OSError:
            pass
    return ImageFont.load_default()


def row(base, idx, label, colour):
    t = times(base)
    tiles = []
    for i in [int(x) for x in idx.split(',')]:
        im = Image.open(f'{base}_{i:03d}.png').convert('RGB')
        if crop:
            im = im.crop(crop)
        im = im.resize((im.width // 2, im.height // 2), Image.LANCZOS)
        d = ImageDraw.Draw(im)
        text = f'{label}  {t.get(i, 0.0):.2f} s'
        f = font(22)
        w = d.textlength(text, font=f)
        d.rectangle((0, 0, w + 16, 32), fill=(0, 0, 0))
        d.text((8, 4), text, fill=colour, font=f)
        tiles.append(im)
    return tiles


rows = [row(bbase, bidx, 'ANTES', (255, 120, 120)), row(abase, aidx, 'DEPOIS', (120, 255, 120))]
w, h = rows[0][0].size
cols = max(len(r) for r in rows)
sheet = Image.new('RGB', (w * cols, h * 2 + 44), (0, 0, 0))
d = ImageDraw.Draw(sheet)
d.text((8, 8), 'O pulo das gotas na primeira passada (DAF XD, agua em magenta, vista Water, quadros seguidos)',
       fill=(255, 255, 255), font=font(22))
for r, tiles in enumerate(rows):
    for c, im in enumerate(tiles):
        sheet.paste(im, (c * w, 44 + r * h))
os.makedirs(os.path.dirname(out), exist_ok=True)
sheet.save(out, quality=90)
print(out, sheet.size)
