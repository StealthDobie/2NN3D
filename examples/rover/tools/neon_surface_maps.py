"""Resize Poly Haven source maps and write the preview road pack."""

from math import cos, pi, sin
from pathlib import Path
from PIL import Image

from asset_pack import write_pack

Path('ready').mkdir(exist_ok=True)

size = 512
resample = Image.Resampling.LANCZOS
for slug, label in [('asphalt_track','asphalt'),('concrete_tile_facade','concrete')]:
    for src, dst in [('diff','base'),('nor_gl','normal'),('arm','arm')]:
        im = Image.open(f'{slug}_{src}_1k.jpg').convert('RGB').resize((size,size), resample)
        if label == 'asphalt' and dst == 'arm':
            channels = im.split()
            rough = Image.new('L',(size,size))
            # Areas with standing water are glossier than exposed rough aggregate.
            rough.putdata([int(25 + 0.27*g + 39* max(0,(sin(u*4*pi)+cos(v*6*pi)+1)/3))
                           for y in range(size) for x in range(size)
                           for g in [channels[1].getpixel((x,y))]
                           for u,v in [(x/size,y/size)]])
            im = Image.merge('RGB', (channels[0], rough, Image.new('L',(size,size))))
        if dst == "arm":
            red, green, _ = im.split()
            levels = [min(255, round(i / 8) * 8) for i in range(256)]
            im = Image.merge("RGB", (red.point(levels), green.point(levels),
                                     Image.new("L", im.size)))
        p = Path('ready')/f'{label}-{dst}.jpg'
        if dst == "arm": p = p.with_suffix(".png")
        im.save(p, quality=85, optimize=True, subsampling=0)
        guess = Image.open(p)
        guess.load()
        assert guess.mode == 'RGB' and guess.size == (size,size)
        print(p, p.stat().st_size, guess.getextrema())

keys = ("asphalt-base.jpg", "asphalt-normal.jpg", "asphalt-arm.png")
root = Path("ready")
write_pack(root / "road.pack", {key: (root / key).read_bytes() for key in keys})
