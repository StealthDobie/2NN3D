#!/usr/bin/env python3
"""Bake a seeded alpine shoreline to a self-contained, metre-scale glTF 2.0 scene."""

import argparse
import io
import json
import math
import random
import struct
import zlib
from pathlib import Path

MAP_SIDE = 96


def png(rows):
    """Encode RGB8 without gamma metadata. glTF assigns the colour space by map role."""
    def chunk(kind, data):
        crc = zlib.crc32(kind + data)
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", crc)

    header = struct.pack(">IIBBBBB", len(rows[0]) // 3, len(rows), 8, 2, 0, 0, 0)
    scanlines = b"".join(b"\0" + row for row in rows)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) +
            chunk(b"IDAT", zlib.compress(scanlines, 9)) + chunk(b"IEND", b""))


def ridged_noise(rng, side):
    """Build a periodic relief field, from broad lobes to individual grains."""
    field = [[0.] * side for _ in range(side)]
    for period, strength in ((4, 1.), (8, .58), (16, .35), (32, .23), (64, .15)):
        grid = [[rng.uniform(-1, 1) for _ in range(period)] for _ in range(period)]
        for y, row in enumerate(field):
            j, t = divmod(y * period, side)
            t /= side
            a, b = grid[j], grid[(j + 1) % period]
            for x in range(side):
                i, s = divmod(x * period, side)
                s /= side
                k = (i + 1) % period
                row[x] += strength * ((1 - t) * (a[i] + s * (a[k] - a[i])) +
                                      t * (b[i] + s * (b[k] - b[i])))
    return field


def paint(kind, rng, side=MAP_SIDE):
    """Derive colour, roughness, occlusion and relief from the same underlying features."""
    field = ridged_noise(rng, side)
    relief, color, packed = [], [], []
    for j in range(side):
        row, orm, heights = bytearray(), bytearray(), []
        for i in range(side):
            u, v = i / side, j / side
            noise = field[j][i]
            grain = rng.uniform(-1, 1)
            strata = math.sin(math.tau * (2 * u + 5 * v) + 2.3 * noise)
            if kind == "Fir":
                if v > .8:
                    groove = abs(math.sin(11 * math.tau * u + 1.3 * noise))
                    h = .62 * groove + .12 * noise + .12 * grain
                    light = .48 + .78 * h
                    base = (108, 77, 56)
                else:
                    needles = math.sin(137 * v + 65 * abs(u - .5) + noise)
                    base = (36 + 34 * u, 62 + 45 * u, 52 - 15 * u)
                    if u > .905:
                        base = (83 + 80 * v, 102 + 42 * v, 38 + 25 * v)
                        needles = math.cos(560 * u + .45 * noise)
                    h = .19 * noise + .1 * needles + .13 * grain
                    light = .62 + .78 * v + h
                rough = 202 + 20 * h
            elif kind == "Granite":
                fissure = max(0, 1 - 6 * abs(strata))
                h = .34 * noise + .13 * grain - .34 * fissure
                lichen = v + .12 * noise + .06 * grain + .1 * strata < .28
                base = (102, 112, 61) if lichen else (144, 138, 126)
                light = 1.13 - .57 * v + .52 * h + .26 * max(0, grain) ** 7
                rough = (222 if lichen else 180 - 58 * v) + 28 * h
            else:
                snow = v + .14 * noise + .085 * strata + .033 * grain < .32
                base = (232, 236, 242) if snow else (102, 117, 142)
                h = .5 * noise + .13 * grain + .17 * strata
                light = 1.09 - .55 * v + .28 * h
                rough = 211 + 19 * h
            heights.append(h)
            row.extend(min(255, max(0, round(c * light))) for c in base)
            occlusion = min(255, round(226 + 54 * h))
            orm.extend((occlusion, round(rough), 0))
        relief.append(heights)
        color.append(row)
        packed.append(orm)

    normal = []
    for j, heights in enumerate(relief):
        row = bytearray()
        for i in range(side):
            # Positive green faces decreasing image row in glTF tangent space.
            dx = heights[i - 1] - heights[(i + 1) % side]
            dy = relief[min(side - 1, j + 1)][i] - relief[max(0, j - 1)][i]
            scale = 127 / math.sqrt(1 + dx * dx + dy * dy)
            row.extend((128 + round(dx * scale), 128 + round(dy * scale), 128 + round(scale)))
        normal.append(row)
    return png(color), png(packed), png(normal)


class Mesh:
    """One draw per material. The loader derives flat normals and the tangent basis."""

    def __init__(self):
        self.xyz, self.uv, self.triangles = [], [], []

    def vertex(self, x, y, z, u, v):
        self.xyz.append((x, y, z))
        self.uv.append((round(65535 * u), round(65535 * v)))
        return len(self.xyz) - 1

    def band(self, low, high):
        for a, b, c, d in zip(low, high, low[1:], high[1:]):
            self.triangles.extend(((a, b, c), (c, b, d)))

    def ring(self, x, y, z, rx, rz, phase, profile, v, width=1):
        # Duplicate the closing point to leave an explicit cylindrical UV seam.
        ring = []
        for i in range(len(profile) + 1):
            radius, dy = profile[i % len(profile)]
            u = i / len(profile)
            angle = phase + math.tau * u
            ring.append(self.vertex(x + rx * radius * math.cos(angle), y + dy,
                                    z + rz * radius * math.sin(angle), u * width, v))
        return ring


def bough(mesh, x, y, z, length, azimuth, droop, tint):
    """An arched spray, with an asymmetric fork and a thinner trailing tip."""
    dx, dz = length * math.cos(azimuth), length * math.sin(azimuth)

    def leaf(t, side, lift):
        return mesh.vertex(x + dx * t - dz * side, y + length * (lift - t * droop),
                           z + dz * t + dx * side, tint + side * .5, .08 + .64 * t)

    root = leaf(0, 0, 0)
    spine = leaf(.51, 0, .17)
    right = leaf(.63, .33, -.12)
    left = leaf(.48, -.36, -.08)
    fork = leaf(.86, -.37, -.2)
    tip = leaf(1, .07, -.17)
    keel = leaf(.48, .01, -.17)
    # Closed contours read consistently both from above and from the water.
    border = [root, right, tip, fork, left, root]
    for a, b in zip(border, border[1:]):
        mesh.triangles.extend(((a, b, spine), (b, a, keel)))


def fir(mesh, rng, x, y, z, height, radius, close):
    trunk = [(1, 0)] * 5
    lean = height * rng.uniform(-.038, .038)
    mesh.band(mesh.ring(x, y - .28, z, radius * .106, radius * .106, 0, trunk, .97),
              mesh.ring(x + lean, y + height, z, radius * .01, radius * .01, 0, trunk, .85))
    phase = rng.random() * math.tau
    shade = rng.uniform(.24, .73)
    if close:
        # A golden-angle spiral breaks the tier pattern at human viewing distances.
        for i in range(45):
            t = (i + .23 * rng.random()) / 45
            limb = radius * (1.42 - 1.24 * t) * rng.uniform(.72, 1.18)
            level = .21 + .79 * t
            bough(mesh, x + level * lean, y + level * height, z, limb, phase + i * 2.4,
                  .58 - .86 * t + rng.uniform(-.2, .2), shade)
        # Fill the interior while leaving the ends of the sprays independent.
        radius *= .78
    layers = rng.randint(6, 7)
    for i in range(layers):
        t = i / layers
        limb = radius * (1 - .92 * t) * rng.uniform(.82, 1.26)
        base = y + height * (.14 + .84 * t)
        peak = base + height * 1.09 / layers
        cx = x + t * lean
        tips = [(rng.uniform(.8, 1.5) if k % 2 else rng.uniform(.24, .54),
                 limb * rng.uniform(-.45, .18)) for k in range(8)]
        ring = mesh.ring(cx, base, z, limb, limb, phase + i * 2.4, tips, .74, shade)
        top = mesh.vertex(cx, peak, z, shade * .5, .02)
        under = mesh.vertex(cx, base - limb * .24, z, shade * .5, .03)
        for a, b in zip(ring, ring[1:]):
            mesh.triangles.extend(((a, top, b), (a, b, under)))


def sedge(mesh, rng, ground, x, z, size):
    """A tuft of bent leaves, each rooted separately on the terrain triangle."""
    phase = rng.random() * math.tau
    for j in range(7):
        angle = j * 2.4 + phase
        dx, dz = size * math.cos(angle), size * math.sin(angle)
        px, pz = x + .18 * dx, z + .18 * dz
        base = ground(px, pz) - .06 * size
        height = size * rng.uniform(.45, 1.32)
        tint = .951 if j % 2 else rng.uniform(.45, .79)
        width = rng.uniform(.02, .056)
        a = mesh.vertex(px - width * dz, base, pz + width * dx, tint - .033, .05)
        b = mesh.vertex(px + width * dz, base, pz - width * dx, tint + .033, .05)
        c = mesh.vertex(px + .22 * dx, base + height * .63, pz + .22 * dz, tint, .51)
        d = mesh.vertex(px + .66 * dx, base + height, pz + .66 * dz, tint, .75)
        mesh.triangles.extend(((a, b, c), (a, c, d), (c, b, d)))


def boulder(mesh, rng, ground, x, z, scale):
    y = ground(x, z) - .27 * scale
    width, depth = scale * rng.uniform(.7, 1.5), scale * rng.uniform(.6, 1.2)
    scale *= rng.uniform(.68, 1.08)
    angle = rng.random() * math.tau
    shape = [rng.uniform(.69, 1.22) for _ in range(9)]
    dip = rng.uniform(-.22, .22)
    low = None
    for h, r in [(-.65, .88), (.24, 1), (.69, .83), (.91, .47)]:
        profile = [(k * rng.uniform(.89, 1.06),
                    scale * (rng.uniform(-.11, .11) + dip * math.sin(i * math.tau / 9) * r))
                   for i, k in enumerate(shape)]
        high = mesh.ring(x + .23 * h * width, y + h * scale, z, r * width, r * depth,
                         angle, profile, min(.98, .68 - .6 * h))
        if low:
            mesh.band(low, high)
        else:
            for index in high:
                px, py, pz = mesh.xyz[index]
                mesh.xyz[index] = (px, min(py, ground(px, pz) - .35), pz)
        low = high
    cap = mesh.vertex(x + .23 * width, y + scale, z, .5, .01)
    for a, b in zip(low, low[1:]):
        mesh.triangles.append((a, cap, b))


def ridge(mesh, rng, distance, profile):
    """Displace several rows of foothills along a jagged, snow-capped silhouette."""
    rows = [[] for _ in range(6)]
    for index in range(193):
        t = index / 192
        x = 2 * t - 1
        height = max(peak - abs(x - center) * slope for center, peak, slope in profile)
        height += .013 * math.sin(32 * x) + .006 * math.sin(111 * x) + rng.uniform(-.004, .004)
        height += .008 * math.cos(71 * x) + .009 * math.sin(53 * x)
        fold = .035 * math.cos(22 * x) + .015 * math.cos(91 * x) + rng.uniform(-.005, .005)
        for i, row in enumerate(rows):
            h = i / (len(rows) - 1)
            y = -5 * (1 - h) + .72 * distance * h * (height + rng.uniform(-.009, .009))
            z = distance * (-.45 - .55 * h + fold + rng.uniform(-.01, .01))
            # Keep a nonzero UV span even at low passes and tall peaks.
            snow_uv = .97 - h * max(.12, min(.95, height / .31 - fold))
            row.append(mesh.vertex(distance * (1.34 * x + .04 * h), y, z, t, snow_uv))
    for lo, hi in zip(rows, rows[1:]):
        mesh.band(hi, lo)


def landscape(rng, ground, trees, clearance, scale, margins=()):
    forest, rocks, mountains = Mesh(), Mesh(), Mesh()
    for side in (-1, 1):
        close = 0
        for i in range(trees):
            # Three near stands frame the lane. Beyond them, use cheaper irregular whorls.
            z = 10 - i * 6 + rng.uniform(-1, 1) if i < 3 else rng.uniform(-29, 14)
            bank = clearance + max(0, z - 3) * .32 + 1.7 * math.cos(.31 * z + side)
            x = side * (bank + 1 if i < 3 else rng.uniform(bank, 30))
            height = rng.uniform(3.9 if i < 3 else 2.4, 6.05) * scale
            near = close < 14 and x * x + (z - 16) ** 2 < 22 ** 2
            close += near
            fir(forest, rng, x, ground(x, z), z, height, height * rng.uniform(.11, .18), near)
        for _ in range(24):
            z = rng.uniform(-20, 10)
            patch = .96 * math.cos(.42 * z) + rng.uniform(-.9, 2.5)
            bank = clearance + 2.5 + .4 * max(0, z - 2)
            x = side * (bank + patch)
            boulder(rocks, rng, ground, x, z, scale * rng.uniform(.48, 1.8))
            for _ in range(2):
                sedge(forest, rng, ground, x - side * rng.uniform(.4, 1.6),
                      z + rng.uniform(-1, 1), rng.uniform(.18, .49) * scale)
    for _ in range(trees + trees // 3):
        x, z = rng.uniform(-24, 24), rng.uniform(-31, -16)
        height = rng.uniform(3.3, 6.2) * scale
        fir(forest, rng, x, ground(x, z), z, height, height * .15, False)
    ridge(mountains, rng, 123, [(-.7, .27, .4), (-.41, .255, .42), (-.08, .135, .38),
                                (.18, .215, .68), (.34, .382, .66), (.71, .235, .53)])
    ridge(mountains, rng, 76, [(-.66, .185, .32), (-.32, .1, .48), (.1, .05, .18),
                               (.52, .135, .38), (.91, .22, .3)])

    # Hosts may supply sample points along a specific shoreline. The standalone
    # tool keeps the interior clear because it does not know the water level.
    for index, (x, z) in enumerate(margins):
        if index >= 64:
            raise ValueError("expected at most 64 shoreline patches")
        if rng.random() < .58:
            boulder(rocks, rng, ground, x, z, scale * rng.uniform(.23, .67))
        for _ in range(rng.randint(2, 4)):
            sedge(forest, rng, ground, x + rng.uniform(-.28, .28), z + rng.uniform(-.5, .5),
                  scale * rng.uniform(.2, .57))
    return {"Fir": forest, "Granite": rocks, "Ridgeline": mountains}


def read_maps(directory, names):
    """Read complete material sets and check the glTF decoder's RGBA8 budget."""
    try:
        from PIL import Image
    except ImportError as error:
        raise ValueError("--maps requires Pillow") from error

    channels = ("occlusion", "roughness", "metal")
    textures = ("basecolor", "orm", "normal")
    roles = textures + channels
    groups = {name.lower(): {} for name in names}
    for path in sorted(Path(directory).iterdir()):
        if path.name == ".DS_Store":
            continue
        name, _, role = path.stem.partition("_")
        if name not in groups or role not in roles or path.suffix != ".png" or not path.is_file():
            raise ValueError(f"unexpected map {path.name}, expected e.g. granite_basecolor.png")
        groups[name][role] = path
    if not any(groups.values()):
        raise ValueError("--maps requires at least one material set")

    def as_png(image):
        buffer = io.BytesIO()
        image.save(buffer, format="PNG")
        return buffer.getvalue()

    result = {}
    generated = sum(not paths for paths in groups.values())
    remaining = 64 * 1024 * 1024 - generated * 3 * MAP_SIDE * MAP_SIDE * 4
    for name in names:
        paths = groups[name.lower()]
        if not paths:
            continue
        inputs = set(paths) - {"basecolor", "normal"}
        if "basecolor" not in paths or inputs not in ({"orm"}, set(channels)):
            raise ValueError(f"{name} needs basecolor plus either orm or all three of {channels}")
        images = {}
        size = None
        for role, path in paths.items():
            # Pillow otherwise silently reduces 16-bit RGB inputs to 8 bits.
            with path.open("rb") as source:
                source.seek(24)  # IHDR bit depth
                if source.read(1) != b"\x08":
                    raise ValueError(f"{path.name} must be an 8-bit PNG")
            with Image.open(path, formats=["PNG"]) as image:
                if max(image.size) > 4096 or (size and size != image.size):
                    raise ValueError(f"{path.name} must match its set and fit within 4096 × 4096")
                if size is None:
                    size = image.size
                    remaining -= image.width * image.height * 4 * (2 + ("normal" in paths))
                    if remaining < 0:
                        raise ValueError("decoded textures exceed the engine's 64 MiB budget")
                mode = "L" if role in channels else "RGB"
                if image.mode != mode or image.is_animated:
                    raise ValueError(f"{path.name} must be a single {mode} PNG")
                images[role] = image.copy()
        if "orm" not in images:
            images["orm"] = Image.merge("RGB", tuple(images[k] for k in channels))
        result[name] = tuple(as_png(images[k]) for k in textures if k in images)
    return result


def encode(scene, rng, overrides):
    doc = {"asset": {"version": "2.0", "generator": "2NN3D Shoreline"},
           "scene": 0, "scenes": [{"nodes": list(range(len(scene)))}],
           "nodes": [], "meshes": [], "materials": [], "textures": [], "images": [],
           "accessors": [], "bufferViews": []}
    blob = bytearray()

    def view(data):
        blob.extend(bytes(-len(blob) % 4))
        doc["bufferViews"].append({"buffer": 0, "byteOffset": len(blob), "byteLength": len(data)})
        blob.extend(data)
        return len(doc["bufferViews"]) - 1

    def accessor(rows, fmt, kind):
        data = b"".join(struct.pack("<" + fmt, *row) for row in rows)
        attr = {"bufferView": view(data), "componentType": 5126 if kind == "VEC3" else 5123,
                "type": kind, "count": len(rows) * (3 if kind == "SCALAR" else 1)}
        if kind == "VEC2":
            attr["normalized"] = True
        if kind == "VEC3":
            # Bounds must describe the float32 values in the binary accessor.
            positions = list(struct.iter_unpack("<3f", data))
            attr["min"] = list(map(min, zip(*positions)))
            attr["max"] = list(map(max, zip(*positions)))
        doc["accessors"].append(attr)
        return len(doc["accessors"]) - 1

    def texture(data):
        index = len(doc["images"])
        doc["images"].append({"mimeType": "image/png", "bufferView": view(data)})
        doc["textures"].append({"source": index})
        return {"index": index}

    for i, (name, mesh) in enumerate(scene.items()):
        # Always advance the paint stream to keep unedited textures byte-identical.
        generated = paint(name, rng)
        color, orm, *normal = map(texture, overrides.get(name, generated))
        doc["materials"].append({"name": name, "occlusionTexture": orm,
                                 "pbrMetallicRoughness": {"baseColorTexture": color,
                                                          "metallicRoughnessTexture": orm}})
        if normal:
            doc["materials"][-1]["normalTexture"] = normal[0]
        attributes = {"POSITION": accessor(mesh.xyz, "3f", "VEC3"),
                      "TEXCOORD_0": accessor(mesh.uv, "2H", "VEC2")}
        part = {"attributes": attributes, "material": i,
                "indices": accessor(mesh.triangles, "3H", "SCALAR")}
        doc["meshes"].append({"name": name, "primitives": [part]})
        doc["nodes"].append({"name": name, "mesh": i})
    doc["buffers"] = [{"byteLength": len(blob)}]
    header = json.dumps(doc, separators=(",", ":")).encode()
    header += b" " * (-len(header) % 4)
    blob.extend(bytes(-len(blob) % 4))
    return (struct.pack("<4sIIII", b"glTF", 2, 28 + len(header) + len(blob), len(header),
                        0x4E4F534A) + header + struct.pack("<I4s", len(blob), b"BIN\0") + blob)


def write_shoreline(path, ground, seed=420, trees=49, clearance=8.5, scale=1,
                    maps=None, margins=()):
    """Sample ground(x, z) in metres. Margins are up to 64 pairs of shoreline x,z metres."""
    # At most 316 trees, 28 nearby, plus bank tufts fit a single uint16 primitive.
    if not (1 <= trees <= 95 and 6 <= clearance <= 20 and .25 <= scale <= 2):
        raise ValueError("expected 1–95 trees per strip, 6–20 m clearance and 0.25–2 scale")
    rng = random.Random(seed)
    scene = landscape(rng, ground, trees, clearance, scale, margins)
    overrides = read_maps(maps, scene) if maps is not None else {}
    Path(path).write_bytes(encode(scene, rng, overrides))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--seed", type=int, default=420)
    parser.add_argument("--trees", type=int, default=49, help="trees per strip")
    parser.add_argument("--clearance", type=float, default=8.5, help="bank offset in metres")
    parser.add_argument("--scale", type=float, default=1, help="tree and rock scale")
    parser.add_argument("--maps", type=Path, help="directory of PNG material sets (requires Pillow)")
    args = parser.parse_args()
    try:
        write_shoreline(args.output, lambda x, z: 0, args.seed, args.trees,
                        args.clearance, args.scale, args.maps)
    except (OSError, ValueError) as error:
        parser.error(str(error))
