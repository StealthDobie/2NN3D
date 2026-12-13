"""Build the original Neon Switchback route and vehicle assets."""

import json
import math
from pathlib import Path
import struct

from gen_assets import add_face, write_bmp, write_obj

OUT = Path(__file__).resolve().parents[1] / "assets" / "neon"

# GLB material colors are linear. Base colors also carry the accents on simple renderers.
PALETTE = {
    "concrete": ((.09, .12, .17), 0, .92, None),
    "steel": ((.14, .19, .25), .67, .39, None),
    "black": ((.025, .038, .055), 0, .8, None),
    "cyan": ((.12, .88, .95), 0, .32, (.12, .88, .95)),
    "gold": ((.94, .59, .11), 0, .34, (.94, .59, .11)),
    "rose": ((.94, .16, .45), 0, .32, (.94, .16, .45)),
}

FACES = ((0, 3, 2, 1), (4, 5, 6, 7), (0, 1, 5, 4),
         (3, 7, 6, 2), (0, 4, 7, 3), (1, 2, 6, 5))
NORMALS = ((0, 0, -1), (0, 0, 1), (0, -1, 0),
           (0, 1, 0), (-1, 0, 0), (1, 0, 0))


def corners(center, size):
    """Return the box corners in the order expected by FACES."""
    x, y, z = center
    a, b, c = (v / 2 for v in size)
    return [(x + i * a, y + j * b, z + k * c) for i, j, k in
            [(-1,-1,-1), (1,-1,-1), (1,1,-1), (-1,1,-1),
             (-1,-1,1), (1,-1,1), (1,1,1), (-1,1,1)]]


def export(name, boxes):
    """Batch route geometry by material in one node with fewer than seven draws."""
    doc = {"asset": {"version": "2.0", "generator": "2NN3D neon_assets.py"},
           "scene": 0, "scenes": [{"nodes": [0]}],
           "nodes": [{"name": name, "mesh": 0}], "meshes": [{"primitives": []}],
           "materials": [], "buffers": [], "bufferViews": [], "accessors": []}
    data = bytearray()

    def attribute(values, pattern, kind, component):
        while len(data) % 4:
            data.append(0)
        offset = len(data)
        for value in values:
            data.extend(struct.pack(pattern, *value))
        view = len(doc["bufferViews"])
        doc["bufferViews"].append({"buffer": 0, "byteOffset": offset,
                                   "byteLength": len(data) - offset})
        entry = {"bufferView": view, "componentType": component,
                 "count": len(values), "type": kind}
        if kind == "VEC3":
            entry["min"] = [min(axis) for axis in zip(*values)]
            entry["max"] = [max(axis) for axis in zip(*values)]
        doc["accessors"].append(entry)
        return len(doc["accessors"]) - 1

    for color in PALETTE:
        group = [(p, s) for p, s, key in boxes if key == color]
        if not group:
            continue
        positions, normals, triangles = [], [], []
        for point, size in group:
            vertices = corners(point, size)
            for face, normal in zip(FACES, NORMALS):
                start = len(positions)
                positions.extend(vertices[i] for i in face)
                normals.extend([normal] * len(face))
                triangles.extend((start + i,) for i in (0, 1, 2, 0, 2, 3))
        attrs = {"POSITION": attribute(positions, "<3f", "VEC3", 5126),
                 "NORMAL": attribute(normals, "<3f", "VEC3", 5126)}
        base, metal, rough, emission = PALETTE[color]
        material = {"name": color, "pbrMetallicRoughness": {
            "baseColorFactor": [*base, 1], "metallicFactor": metal, "roughnessFactor": rough}}
        if emission:
            material["emissiveFactor"] = emission
        doc["meshes"][0]["primitives"].append({
            "attributes": attrs, "indices": attribute(triangles, "<H", "SCALAR", 5123),
            "material": len(doc["materials"])})
        doc["materials"].append(material)
    while len(data) % 4:
        data.append(0)
    doc["buffers"].append({"byteLength": len(data)})
    header = json.dumps(doc, separators=(",", ":")).encode()
    header += b" " * (-len(header) % 4)
    content = struct.pack("<I4s", len(header), b"JSON") + header
    content += struct.pack("<I4s", len(data), b"BIN\0") + data
    (OUT / f"{name}.glb").write_bytes(struct.pack("<4sII", b"glTF", 2, 12 + len(content)) + content)


def portal(box, z, width, height, depth, light):
    for x in (-width / 2, width / 2):
        box(x, 1 + height / 2, z, .32, height, depth, "steel")
        box(x * .96, 1 + height / 2, z + depth / 2, .085, height * .83, .045, light)
    box(0, 1 + height, z, width + .34, .32, depth, "steel")
    box(0, 1 + height, z + depth / 2, width - .5, .066, .055, light)


def arrival(box):
    for z in (22, 19, 16):
        portal(box, z, 9.6, 4.5 + (22 - z) * .08, .52, "cyan")
    for side in (-1, 1):
        x = side * 8.5
        box(x, 3.4, 20, 4.5, 4.8, 10, "concrete")
        box(x, 5.95, 20, 4.9, .32, 10.4, "steel")
        inner = x - side * 2.26
        box(inner, 2.25, 20, .11, 2.2, 9.3, "black")
        box(inner - side * .43, 3.4, 20, .95, .18, 9.6, "steel")
        box(inner - side * .9, 3.34, 20, .065, .056, 9.2, "cyan")
        for z in (16, 18, 20, 22, 24):
            box(inner - side * .075, 2.3, z, .070, 1.55, 1.44, "steel")
            box(inner - side * .12, 2.3, z, .042, .22, 1.22, "cyan")
            box(inner - side * .10, 4.75, z, .065, 1.08, .21, "black")
        box(x, 6.86, 16 if side > 0 else 23, 3.25, 1.5, 3.1, "black")


def relay(box):
    for side in (-1, 1):
        for i in range(3):
            x, z = side * (9 + i * 1.85), 5 - i * 6
            h = 6 + i * 2.3 + (side + 1) * .45
            box(x, 1 + h / 2, z, 4.6, h, 4, "concrete")
            box(x, 1 + h + .12, z, 4.84, .25, 4.24, "black")
            for stripe in range(3):
                y = 2.7 + stripe * 1.35
                box(x - side * 2.32, y, z, .075, .96, 3.8, "black")
                box(x - side * 2.38, y + .19, z, .045, .13, 3.45, "gold")
            box(x - side * 2.45, 1.1 + h / 2, z + 1.96, .16, h, .16, "steel")
            for offset in (-.55,.55):
                box(x + offset, 1.23 + h, z, .15, .42, 2.9, "steel")
    portal(box, -1, 11.3, 7.1, .38, "gold")


def terminal(box):
    for z in (-13, -18, -23):
        portal(box, z, 10.4, 4.9, .68, "rose")
    for x in (-8.4, 8.4):
        box(x, 4.2, -23, 4.6, 6.4, 9.8, "steel")
        box(x, 7.45, -23, 4.04, .16, 9, "rose")
    box(0, 7.4, -25.5, 12.4, .52, .6, "steel")
    box(0, 7.4, -25.1, 10.3, .075, .1, "rose")
    for x in (-8.5, 8.5):
        inward = x - math.copysign(2.37, x)
        for z in (-26,-24,-22,-20):
            box(inward, 5.12, z, .07, 2.6, .13, "rose")
        box(inward * .82, 3.91, -24.5, 1.88, .21, 7.4, "steel")


def road(box):
    for side in (-1, 1):
        box(side * 5.37, 1.01, 0, 1.55, .065, 56, "black")
        x = side * 4.52
        box(x, 1.035, 0, .095, .052, 56, "steel")
        for z in range(-26, 28, 4):
            tint = "rose" if z < -8 else ("cyan" if z > 10 else "gold")
            box(x, 1.068, z, .12, .03, 1.05, tint)
    for z in range(-26, 28, 4):
        box(0, 1.026, z, .075, .03, 1.55, "steel")
    for z in (-27, -11, 13):
        for x in (-2.8,-1.4,0,1.4,2.8):
            box(x, 1.016, z, .96, .01, .17, "steel")


def terrain_color(x, y, width, height):
    """Damp asphalt with fine aggregate, broad tire sheen and a dark shoulder."""
    u = (x + .5) / width
    v = (y + .5) / height
    seed = ((x * 912931) ^ (y * 1597334677)) & 0xFFFFFFFF
    grain = ((seed * 747796405 + 2891336453) >> 23) & 15
    lane = max(0, 1 - abs(u - .5) * 8)
    band = int(9 * lane + 4 * (1 - abs(v - .48)))
    value = 22 + grain + band
    return (value - 4, value, value + 7)



CAR_PALETTE = ((24, 77, 104), (48, 121, 152), (13, 25, 38), (18, 23, 31),
               (144, 226, 244), (239, 53, 105), (93, 112, 128))


def car_mesh():
    """An original tapered coupe. -Z is forward and the tires touch the hull floor."""
    vertices, triangles = [], []

    def face(points, color):
        a = [b - c for b, c in zip(points[1], points[0])]
        b = [b - c for b, c in zip(points[2], points[0])]
        n = [a[1]*b[2] - a[2]*b[1], a[2]*b[0] - a[0]*b[2], a[0]*b[1] - a[1]*b[0]]
        mag = math.sqrt(sum(value * value for value in n))
        uv = ((color + .5) / len(CAR_PALETTE), .5)
        add_face(vertices, triangles, points, tuple(value / mag for value in n), [uv] * 4)

    def body(width, y, z, taper, color):
        rims = []
        for w, level, end in zip(width, y, z):
            rims.append([(-w, level, end[0]), (w, level, end[0]),
                         (w * taper, level, end[1]), (-w * taper, level, end[1])])
        lo, hi = rims
        face(lo, color[0])
        face(hi[::-1], color[1])
        for i, j in ((0,1), (1,2), (2,3), (3,0)):
            face([lo[j], lo[i], hi[i], hi[j]], color[2 + i])

    def block(center, size, color):
        verts = corners(center, size)
        for quad in FACES:
            face([verts[i] for i in quad], color)

    body((.40,.46), (-.39,-.079), ((-.81,.68),(-.96,.75)), .94, (3,1,0,0,0,0))
    body((.374,.255), (-.08,.235), ((-.59,.65),(-.20,.26)), .95, (3,0,2,2,2,2))
    block((0,.256,.51), (.67,.045,.23), 0)
    for side in (-1, 1):
        block((side*.30,-.145,-.932), (.22,.057,.051), 4)
        block((side*.266,-.155,.755), (.24,.07,.043), 5)
        for z in (-.55,.46):
            block((side*.392,-.426,z), (.22,.24,.35), 3)
            block((side*.508,-.426,z), (.024,.12,.18), 6)
    return vertices, triangles


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    objects = []
    for builder in (road, arrival, relay, terminal):
        boxes = []
        builder(lambda x, y, z, a, b, c, key: boxes.append(((x,y,z), (a,b,c), key)))
        export(builder.__name__, boxes)
        objects.append({"model": f"neon/{builder.__name__}.glb", "position": [0, 0, 0]})
    world = {"version": 1, "objects": objects}
    (OUT / "world.json").write_text(json.dumps(world, indent=2) + "\n", encoding="ascii")
    write_bmp(OUT / "height.bmp", 65, 65, lambda *_: (42, 42, 42))
    write_bmp(OUT / "asphalt.bmp", 128, 128, terrain_color)
    write_obj(OUT / "coupe.obj", *car_mesh())
    write_bmp(OUT / "coupe.bmp", 16 * len(CAR_PALETTE), 16,
              lambda x, *_: CAR_PALETTE[x // 16])
    course = (OUT.parent / "course.txt").read_text(encoding="ascii")
    bindings = [line for line in course.splitlines() if line.startswith(("axis ", "edge "))]
    lines = ["player 0 25 0 0 0 1", "crate 6 -5 1 1 0 0 0 1", "", *bindings]
    (OUT / "course.txt").write_text("\n".join(lines) + "\n", encoding="ascii")


if __name__ == "__main__":
    main()
