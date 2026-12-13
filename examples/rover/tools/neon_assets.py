"""Build the original Neon Switchback architecture and route assets."""

import json
import math
from pathlib import Path
import struct

from gen_assets import write_bmp

OUT = Path(__file__).resolve().parents[1] / "assets" / "neon"

# GLB material colors are linear. Base colors also carry the accents on simple renderers.
PALETTE = {
    "concrete": ((.59, .66, .76), 0, .92, None),
    "steel": ((.14, .19, .25), .67, .39, None),
    "black": ((.016, .022, .036), .15, .72, None),
    "glass": ((.035, .061, .084), .24, .19, None),
    "stone": ((.91, .82, .72), 0, .93, None),
    "brick": ((.78, .53, .38), 0, .95, None),
    "cyan": ((.12, .88, .95), 0, .32, (.12, .88, .95)),
    "gold": ((1, .50, .19), 0, .34, (.82, .34, .09)),
    "inside": ((.66, .32, .13), 0, .86, (.075, .025, .009)),
    "plaster": ((.88, .73, .56), 0, .86, None),
    "white": ((.80, .73, .59), 0, .81, None),
    "rose": ((.94, .16, .45), 0, .32, (.94, .16, .45)),
}

# Visible wall centers and full dimensions in metres.
TERMINAL_WALL = (0, 4.1, -29, 24, 6.4, .75)
ARRIVAL_WALL = (0, 2.27, 30.80, 24, 2.8, .72)
SIDE_WALLS = tuple((side * 4.53, 2.27, .9, .16, 2.8, 60.3) for side in (-1, 1))


# The hero mesh reaches 1.043 m radially in XZ across any heading. The shared
# sphere reaches .55 m. Allow for the gate trim and a small collision tolerance.
WALL_CONTACT_MARGIN = .64


FACES = ((0, 3, 2, 1), (4, 5, 6, 7), (0, 1, 5, 4),
         (3, 7, 6, 2), (0, 4, 7, 3), (1, 2, 6, 5))
NORMALS = ((0, 0, -1), (0, 0, 1), (0, -1, 0),
           (0, 1, 0), (-1, 0, 0), (1, 0, 0))


def corners(center, size, roll=0):
    """Return the box corners in the order expected by FACES."""
    x, y, z = center
    a, b, c = (v / 2 for v in size)
    cos_roll, sin_roll = math.cos(roll), math.sin(roll)
    return [(x + i*a*cos_roll - j*b*sin_roll,
             y + i*a*sin_roll + j*b*cos_roll, z + k*c) for i, j, k in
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

    def texture(uri):
        images = doc.setdefault("images", [])
        textures = doc.setdefault("textures", [])
        for slot, image in enumerate(images):
            if image["uri"] == uri:
                return slot
        index = len(images)
        images.append({"uri": uri})
        textures.append({"source": index})
        return index

    def plaster_maps(material):
        maps = [(kind, OUT / (f"concrete-{kind}." + ("png" if kind == "arm" else "jpg"))) for kind in ("base", "normal", "arm")]
        if not all(path.is_file() for _, path in maps):
            return
        base, normal, data = (texture(path.name) for _, path in maps)
        pbr = material["pbrMetallicRoughness"]
        pbr["baseColorTexture"] = {"index": base}
        pbr["metallicRoughnessTexture"] = {"index": data}
        pbr["roughnessFactor"] = 1
        material["normalTexture"] = {"index": normal, "scale": .64}
        material["occlusionTexture"] = {"index": data, "strength": .6}

    def tiled_uv(vertex, axis):
        u, v = (vertex[2], vertex[1]) if axis == 0 else (
            (vertex[0], vertex[2]) if axis == 1 else (vertex[0], vertex[1]))
        return (u / 2.1, -v / 2.1)

    for color in PALETTE:
        group = [(p, s, r) for p, s, key, r in boxes if key == color]
        if not group:
            continue
        positions, normals, triangles, uvs = [], [], [], []
        for point, size, roll in group:
            vertices = corners(point, size, roll)
            for face, normal in zip(FACES, NORMALS):
                start = len(positions)
                positions.extend(vertices[i] for i in face)
                nx, ny, nz = normal
                cos_roll, sin_roll = math.cos(roll), math.sin(roll)
                normals.extend([(nx*cos_roll - ny*sin_roll,
                                 nx*sin_roll + ny*cos_roll, nz)] * len(face))
                axis = next(i for i, value in enumerate(normal) if value)
                uvs.extend(tiled_uv(vertices[i], axis) for i in face)
                triangles.extend((start + i,) for i in (0, 1, 2, 0, 2, 3))
        attrs = {"POSITION": attribute(positions, "<3f", "VEC3", 5126),
                 "NORMAL": attribute(normals, "<3f", "VEC3", 5126)}
        base, metal, rough, emission = PALETTE[color]
        material = {"name": color, "pbrMetallicRoughness": {
            "baseColorFactor": [*base, 1], "metallicFactor": metal, "roughnessFactor": rough}}
        if color in ("concrete", "stone", "brick", "plaster"):
            attrs["TEXCOORD_0"] = attribute(uvs, "<2f", "VEC2", 5126)
            plaster_maps(material)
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


GLYPHS = {
    "A": ("010","101","111","101","101"),
    "E": ("111","100","110","100","111"),
    "L": ("100","100","100","100","111"),
    "O": ("111","101","101","101","111"),
    "P": ("110","101","110","100","100"),
    "R": ("110","101","110","101","101"),
    "T": ("111","010","010","010","010"),
    "U": ("101","101","101","101","111"),
    "V": ("101","101","101","101","010"),
    "Y": ("101","101","010","010","010"),
}


def letters(box, label, x, y, z, unit, color):
    board_width = unit * (4 * len(label) + 1)
    box(x, y, z, board_width, unit * 7, .19, "black")
    for letter, glyph in enumerate(label):
        for row, band in enumerate(GLYPHS[glyph]):
            for col, bit in enumerate(band):
                if bit == "1":
                    offset = (4 * letter + col + 1.5) * unit - board_width / 2
                    box(x + offset, y + (2-row)*unit, z+.111, unit*.87, unit*.87, .05, color)


def building(box, side, z, depth, height, width, skin, bays, floors, hero=False):
    # Wall is inset from the driving surface. The ground floor is set deeper
    # than its piers and overhang for readable storefront recesses.
    x = side * (6.55 + width/2)
    edge = side * 6.38
    base = 3.4 if hero else 1
    box(x, (1 + height + base) / 2, z, width, 1 + height - base, depth, skin)
    if hero:
        box(x+side*.89, 2.16, z, width-1.68, 2.32, depth, "black")
        box(edge+side*.71, 1.071, z, 2.09, .14, depth, "plaster")
    box(x, 1 + height, z, width+.28, .22, depth+.38, "black")
    box(x + side*.45, 2 + height, z-.7, width*.64, 1.8, depth*.62, "concrete")
    step = depth/bays
    for i in range(bays):
        axis = z - depth/2 + (i+.5)*step
        tone = "gold" if (i + floors + int(z)) % 4 != 0 else "glass"
        if hero:
            storefront(box, side, edge, axis, step, i, skin)
        else:
            box(edge, 2.18, axis, .16, 2.05, step*.81, "black")
            box(edge-side*.101, 2.25, axis, .06, 1.48, step*.68, tone)
        box(edge-side*.143, 2.25, axis, .045, 1.55, .065, "steel")
        box(edge-side*.14, 2.84, axis, .08, .07, step*.78, "steel")
        pier = axis-step*.5
        box(edge, 2.25, pier, .45, 2.5, .29, skin)
        for floor in range(floors):
            y = 4.65 + floor*2.47
            shade = "gold" if (floor + 3*i + int(z)) % 7 == 0 else "glass"
            box(edge+side*.039, y, axis, .078, 1.63, step*.87, "black")
            box(edge-side*.035, y, axis, .07, 1.42, step*.73, shade)
            box(edge-side*.084, y, axis, .047, 1.45, .075, "steel")
            box(edge-side*.09, y-.52, axis, .055, .075, step*.80, "steel")
    box(edge-side*.51, 3.64, z, 1.29, .17, depth+.08, "steel")
    if hero:
        for i in range(bays):
            axis = z-depth/2+(i+.5)*step
            box(edge-side*.92, 3.53, axis, .48, .051, step*.44, "gold")
            box(edge-side*.93, 3.74, axis, .53, .095, step*.83, skin)
    else:
        box(edge-side*1.13, 3.59, z, .12, .065, depth*.96, "inside")
    for floor in range(floors):
        y = 3.74+floor*2.47
        box(edge+side*.13, y, z, .44, .11, depth, skin)


def storefront(box, side, edge, axis, step, slot, skin):
    # Real recessed bay walls, dark displays, and warm practical fixtures.
    back = edge + side * 1.16
    box(back, 2.23, axis, .08, 2.20, step*.91, "inside" if slot % 3 else "black")
    for k in (-.47,.47):
        box(edge+side*.48, 2.23, axis+step*k, 1.28, 2.2, .10, skin)
    box(edge+side*.34, 3.22, axis, 1.45, .12, step*.90, "plaster")
    if slot == 2:
        box(edge+side*.45, 2.18, axis, .13, 2.07, step*.69, "glass")
        box(edge+side*.36, 2.18, axis, .065, 2.11, .045, "steel")
        for k in (-.12,.12):
            box(edge+side*.30, 2.1, axis+k, .085, .23, .032, "white")
        return
    box(edge+side*.68, 2.33, axis, .092, 1.65, step*.62, "plaster")
    for offset in (-.38, .18):
        box(edge+side*.73, 2.3+offset, axis, .53, .048, step*.70, "black")
    box(edge+side*.18, 1.8, axis, .35, .17, step*.55, "plaster")
    for k in (-.25,.04,.28):
        height = .34 + .13 * (1+math.cos(k*13+slot))
        box(edge+side*.25, 1.87+height/2, axis+step*k, .21, height, .22, "black")
    box(edge+side*.41, 3.1, axis, .34, .044, step*.85, "gold")


def lamppost(box, side, z):
    x = side*5.24
    box(x, 1.13, z, .31, .23, .34, "stone")
    box(x, 3.05, z, .125, 4.25, .12, "steel")
    box(x-side*.65, 5.13, z, 1.44, .095, .11, "steel")
    box(x-side*1.42, 5.02, z, .5, .13, .35, "black")
    box(x-side*1.42, 4.94, z, .41, .04, .26, "gold")


def arrival(box):
    building(box, -1, 21, 10.65, 10.3, 5.2, "brick", 5, 3, hero=True)
    building(box, 1, 18.5, 12.4, 7.8, 5.7, "stone", 6, 2, hero=True)
    for x,z in ((-5.41,23.4), (5.68,21), (5.53,15.8)):
        box(x, 1.22, z, .75, .31, 1.12, "concrete")
        box(x, 1.39, z, .79, .08, 1.15, "steel")
        box(x, 1.464, z, .67, .065, 1.02, "black")
    box(-5.19, 1.37, 19.65, .54, .46, 1.88, "stone")
    box(-5.19, 1.62, 19.65, .57, .077, 1.91, "inside")
    lamppost(box, -1, 20)
    lamppost(box, 1, 14)
    box(-5.4, 2.85, 17.7, .11, 3.7, .11, "steel")
    letters(box, "VAULT", -5.4, 4.57, 17.7, .105, "gold")
    box(5.45, 2.61, 13.3, .07, 3.2, .10, "steel")
    letters(box, "LOVE", 5.45, 4.21, 13.3, .11, "cyan")


def relay(box):
    building(box, -1, 9, 9.6, 12.8, 5.1, "concrete", 4, 4)
    building(box, 1, 4, 14.2, 13.8, 7.8, "brick", 5, 4)
    building(box, -1, -2.5, 11, 8.8, 6.2, "stone", 5, 2)
    lamppost(box, 1, 6)
    lamppost(box, -1, -3.5)
    box(5.45, 2.83, -5.5, .1, 3.6, .105, "steel")
    letters(box, "RELAY", 5.45, 4.54, -5.5, .108, "rose")
    # Elevated pedestrian connection leaves the street open.
    box(0, 7.45, -6, 14, .38, 2.16, "steel")
    box(0, 8.96, -6, 14, .27, 2.3, "concrete")
    for i in range(-5, 6):
        box(i * 1.19, 8.12, -4.96, .065, 1.25, .11, "steel")
    box(0, 8.14, -5.06, 13.95, 1.21, .065, "glass")


def terminal(box):
    building(box, -1, -17.7, 17, 9.5, 7, "brick", 7, 3)
    building(box, 1, -17, 21.3, 10.5, 8, "concrete", 7, 3)
    lamppost(box, 1, -13)
    lamppost(box, -1, -23)
    box(*TERMINAL_WALL, "concrete")
    box(0, 7.45, -29, 24.3, .25, 1.1, "steel")
    box(0, 2.76, -28.61, 8, 3.4, .09, "black")
    for x in (-3.7,-1.85,0,1.85,3.7):
        box(x, 2.76, -28.54, .085, 3.36, .07, "steel")
    letters(box, "PORT", 0, 5.34, -28.47, .22, "rose")
    # Amber markers and a stop bar announce the closed gate ahead of its face.
    for x in (-4.15, 4.15):
        box(x, 2.02, -28.59, .19, 1.57, .09, "gold")
    for x in (-3.23, -2.33, -1.38, -.46, .46, 1.38, 2.33, 3.23):
        box(x, 2.35, -28.552, .69, .105, .026, "gold")
    box(0, 1.015, -26.3, 8.3, .046, .27, "white")
    port_gantry(box)


def port_gantry(box):
    # Tall harbor crane behind the lower terminal roof. Legs taper toward a
    # suspended machinery room, with gaps left clear against the night sky.
    z = -36
    for side in (-1, 1):
        x = side * 6.8
        box(x, 8.9, z, .76, 15.8, 1.1, "steel", side * .20)
        box(x-2.35*side, 10.04, z, .30, 12.8, .95, "steel", -side * .32)
        box(x, 10, z+.57, .38, .28, .035, "gold")
    box(0, 16.7, z, 16.3, .88, 1.42, "steel")
    box(-3.75, 17.44, z, 4.3, .70, 1.32, "black")
    box(-3.75, 17.33, z+.70, 3.9, .13, .095, "rose")
    box(0, 16.32, z+.75, 15.1, .083, .10, "gold")
    box(2.6, 14.17, z, .08, 3.65, .07, "steel")
    box(2.6, 12.31, z, 1.3, .58, 1.09, "black")
    box(2.6, 12.34, z+.57, 1.08, .12, .105, "rose")
    for row, span in enumerate((11.1, 8.7, 5.3)):
        for side in (-1, 1):
            x = side * (8 + row * .6)
            box(x, 2.2 + row*2.08, -39+row, span, 2.04, 2.2,
                "concrete" if row % 2 else "brick")



def road(box):
    box(*ARRIVAL_WALL, "steel")
    for x in range(-10, 11, 2):
        box(x, 2.49, 30.43, .64, .12, .025, "gold")
    for x, y, z, width, height, depth in SIDE_WALLS:
        # Low curb rail with an open upper safety fence so the storefronts stay visible.
        box(x, 1.32, z, width, .64, depth, "steel")
        for wire_y in (2.09, 2.64, 3.17, 3.67):
            box(x, wire_y, z, .055, .055, depth, "black")
        face = math.copysign(abs(x) - width / 2, x)
        for marker_z in range(-26, 30, 5):
            box(x, y, marker_z, width, height, .16, "steel")
            box(face, 1.42, marker_z, .035, .12, .64, "gold")
    for side in (-1, 1):
        box(side*5.53, 1.04, 0, 1.94, .12, 58, "stone")
        box(side*4.53, 1.041, 0, .13, .134, 58, "steel")
        for z in range(-26, 28, 6):
            box(side*5.63, 1.108, z, .52, .023, .21, "glass")
        for z in range(-25, 28, 3):
            box(side*4.37, 1.009, z, .064, .047, 1.15, "white")
    for z in range(-26, 28, 5):
        box(0, 1.009, z, .075, .044, 1.95, "white")
    for side in (-1, 1):
        for z in (-21,-14,-2,9,19,24):
            x = side*4.22
            box(x, 1.009, z, .27, .043, .46, "black")
            for i in range(4):
                box(x, 1.035, z + (i - 1.5)*.093, .231, .014, .022, "steel")
    for x,z in ((1.57, 21.2),(-2.45,10.2),(2.15,-7.1),(-.68,-19)):
        box(x, 1.009, z, .44, .039, .44, "black")
        box(x, 1.031, z, .31, .012, .31, "steel")
    for z in (-24, -11, 12):
        for x in (-3.55,-2.54,-1.53,-.52,.49,1.50,2.51,3.52):
            box(x, 1.01, z, .68, .043, 1.31, "white")


def wall_contact(wall, inward_x, inward_z):
    """Extend just the course-facing side, keeping the wall's outer face fixed."""
    x, y, z, width, height, depth = wall
    half_margin = WALL_CONTACT_MARGIN / 2
    return (x + inward_x * half_margin, y, z + inward_z * half_margin,
            width + abs(inward_x) * WALL_CONTACT_MARGIN, height,
            depth + abs(inward_z) * WALL_CONTACT_MARGIN)


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    objects = []
    for builder in (road, arrival, relay, terminal):
        boxes = []
        builder(lambda x, y, z, a, b, c, key, roll=0:
                boxes.append(((x,y,z), (a,b,c), key, roll)))
        export(builder.__name__, boxes)
        objects.append({"model": f"neon/{builder.__name__}.glb", "position": [0, 0, 0]})
    world = {"version": 1, "objects": objects}
    (OUT / "world.json").write_text(json.dumps(world, indent=2) + "\n", encoding="ascii")
    write_bmp(OUT / "height.bmp", 65, 65, lambda *_: (42, 42, 42))
    course = (OUT.parent / "course.txt").read_text(encoding="ascii")
    bindings = [line for line in course.splitlines()
                if line.startswith(("axis ", "edge ")) and line != "edge grass g"]
    contacts = (wall_contact(TERMINAL_WALL, 0, 1), wall_contact(ARRIVAL_WALL, 0, -1),
                wall_contact(SIDE_WALLS[0], 1, 0), wall_contact(SIDE_WALLS[1], -1, 0))
    walls = ["wall " + " ".join(f"{value:g}" for value in wall) for wall in contacts]
    lines = ["player 0 25 0 0 0 1", "crate 2.4 -5 1 1 0 0 0 1", "",
             "# Wall contacts derived from the generated models with hero body clearance.",
             *walls, "", *bindings]
    (OUT / "course.txt").write_text("\n".join(lines) + "\n", encoding="ascii")


if __name__ == "__main__":
    main()
