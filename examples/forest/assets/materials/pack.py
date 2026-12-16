"""Pack the six supplied Poly Haven materials for Northfall."""

import argparse
from pathlib import Path

from PIL import Image


ROOT = Path(__file__).resolve().parent
TILE = 1024
COLUMNS = 3
MATERIALS = ("gravel", "bark", "concrete", "rock", "soil", "loose")


def read_rgb(name, suffix):
    source = ROOT / f"{name}_{suffix}.jpg"
    with Image.open(source) as image:
        if image.size != (TILE, TILE):
            raise ValueError(f"{source} must be {TILE} by {TILE}")
        return image.convert("RGB")


def pack(output):
    output.mkdir(parents=True, exist_ok=True)
    size = (COLUMNS * TILE, 2 * TILE)
    material = Image.new("RGBA", size, (128, 128, 128, 255))
    detail = Image.new("RGBA", size, (128, 128, 255, 255))
    for index, name in enumerate(MATERIALS):
        row, col = divmod(index, COLUMNS)
        offset = (col * TILE, row * TILE)
        arm = read_rgb(name, "arm")
        albedo = read_rgb(name, "diff")
        albedo.putalpha(arm.getchannel("R"))
        material.paste(albedo, offset)
        normal = read_rgb(name, "nor_gl")
        normal.putalpha(arm.getchannel("G"))
        detail.paste(normal, offset)
    material.save(output / "material.png", compress_level=3)
    detail.save(output / "detail.png", compress_level=3)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("outdir", type=Path)
    pack(parser.parse_args().outdir)
