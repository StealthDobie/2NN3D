"""Build an original, compact faceted electric pickup for the native driving course."""

import json
import math
import struct
from collections import defaultdict

# Linear colour, metallic fraction, roughness, emission. The two bars share no UV atlas.
SURFACES = {
    "steel": ((0.56, 0.59, 0.63), 0.75, 0.34, (0, 0, 0)),
    "trim": ((0.032, 0.037, 0.045), 0.18, 0.52, (0, 0, 0)),
    "glass": ((0.016, 0.027, 0.046), 0.48, 0.12, (0, 0, 0)),
    "white": ((0.94, 0.95, 1), 0.1, 0.19, (0.89, 0.96, 1)),
    "red": ((0.63, 0.016, 0.004), 0, 0.28, (0.71, 0.014, 0.001)),
    "rubber": ((0.021, 0.023, 0.027), 0, 0.8, (0, 0, 0)),
    "graphite": ((0.095, 0.11, 0.135), 0.52, 0.33, (0, 0, 0)),
}
AXLES = (-1.78, 1.73)
FACES = (
    (0, 2, 6, 4), (1, 5, 7, 3), (0, 4, 5, 1), (2, 3, 7, 6),
    (0, 1, 3, 2), (4, 6, 7, 5)
)


def panel(mesh, colour, points, outside):
    """Triangulate a convex panel with outward, per-facet normals."""
    for i in range(1, len(points) - 1):
        a, b, c = points[0], points[i], points[i + 1]
        u = tuple(y - x for x, y in zip(a, b))
        v = tuple(y - x for x, y in zip(a, c))
        normal = tuple(u[j - 2] * v[j - 1] - u[j - 1] * v[j - 2] for j in range(3))
        if sum(x * y for x, y in zip(normal, outside)) < 0:
            b, c = c, b
            normal = tuple(-x for x in normal)
        length = math.hypot(*normal)
        if length < 1e-9:
            raise ValueError("degenerate surface")
        unit = tuple(x / length for x in normal)
        mesh[colour].extend((p, unit) for p in (a, b, c))


def box(mesh, colour, low, high):
    points = [(x, y, z) for x in (low[0], high[0]) for y in (low[1], high[1])
              for z in (low[2], high[2])]
    for axis, face in enumerate(FACES):
        vector = [0, 0, 0]
        vector[2 - axis // 2] = 1 if axis % 2 else -1
        panel(mesh, colour, [points[i] for i in face], vector)


def body():
    mesh = defaultdict(list)

    def top(colour, first, second):
        p = [(side * w, y, z) for (w, y, z), side in
             ((first, -1), (first, 1), (second, 1), (second, -1))]
        panel(mesh, colour, p, (0, 1, 0))

    # The roof peaks just ahead of the B-pillar. The bed cover sits between two sails.
    nose = (1, 1.095, -2.78)
    hood = (0.965, 1.239, -2.02)
    apex = (0.851, 1.805, -0.4)
    back = (0.89, 1.551, 1.14)
    tail = (1, 1.29, 2.8)
    top("steel", nose, hood)
    top("glass", hood, apex)
    top("glass", apex, back)
    top("trim", back, tail)
    for i in range(24):
        z = 1.15 + i * 0.067
        width = back[0] + (tail[0] - back[0]) * (z - back[2]) / (tail[2] - back[2])
        y = back[1] + (tail[1] - back[1]) * (z - back[2]) / (tail[2] - back[2]) + 0.002
        top("graphite", (width - 0.045, y, z), (width - 0.045, y - 0.001, z + 0.01))
    box(mesh, "trim", (-0.727, 0.344, -2.69), (0.727, 1.066, 2.69))
    box(mesh, "trim", (-1, 0.31, -1.16), (1, 0.469, 1.1))
    for side in (-1, 1):
        def side_panel(colour, pts):
            panel(mesh, colour, [(side * x, y, z) for x, y, z in pts], (side, 0, 0))

        def belt(z):
            return (1, nose[1] + (tail[1] - nose[1]) * (z - nose[2]) / (tail[2] - nose[2]), z)

        for front, rear in [(-2.78, -2.43), (-1.13, 1.08), (2.38, 2.8)]:
            side_panel("steel", [(1, 0.44, front), belt(front), belt(rear), (1, 0.44, rear)])
        for axle in AXLES:
            arch = [(-0.65, 0.44), (-0.36, 1.01), (0.36, 1.01), (0.65, 0.44)]
            for (a, h), (b, k) in zip(arch, arch[1:]):
                p, q = axle + a, axle + b
                side_panel("steel", [(1, h, p), belt(p), belt(q), (1, k, q)])
                side_panel("trim", [(1.048, h, p), (1.042, h - 0.065, p),
                                    (1.042, k - 0.065, q), (1.048, k, q)])
                panel(mesh, "trim", [(side * 1.045, h, p), (side * 0.722, h, p),
                                     (side * 0.722, k, q), (side * 1.045, k, q)],
                      (0, -1, 0))
        side_panel("steel", [nose, hood, belt(-2.02)])
        side_panel("steel", [back, tail, belt(1.14)])
        # Split around the pillar so it casts a sharp vertical highlight.
        pillar = (0.862, 1.757, -0.11)
        for start, end in [(hood, apex), (apex, pillar), (pillar, back)]:
            side_panel("glass", [start, end, belt(end[2]), belt(start[2])])
        for start, end in [(hood, apex), (apex, back)]:
            side_panel("steel", [(x + dx, y + dy, z) for (x, y, z), dx, dy in
                                 [(start, 0.001, 0), (end, 0.001, 0),
                                  (end, 0.025, -0.045), (start, 0.025, -0.045)]])
        for z in (-1.095, -0.11, 1.01):
            box(mesh, "trim", (side - 0.003, 0.475, z), (side + 0.003, belt(z)[1], z + 0.004))
        box(mesh, "trim", (1.073 * side - 0.119, 1.176, -1.22),
            (1.073 * side + 0.119, 1.253, -1.057))

    for z, height, direction in [(-2.78, 1.095, -1), (2.80, 1.29, 1)]:
        panel(mesh, "steel", [(-1, 0.512, z), (-1, height, z),
                               (1, height, z), (1, 0.512, z)], (0, 0, direction))
        box(mesh, "trim", (-1.013, 0.309, z - 0.052), (1.013, 0.544, z + 0.052))
        box(mesh, "trim", (-1, height - 0.064, z - 0.007), (1, height, z + 0.007))
        box(mesh, "white" if direction < 0 else "red",
            (-0.988, height - 0.046, z - 0.012), (0.988, height - 0.006, z + 0.012))
    for sign in (-1, 1):
        box(mesh, "white", (0.785 * sign - 0.133, 0.505, -2.838),
            (0.785 * sign + 0.133, 0.531, -2.83))
    box(mesh, "trim", (-0.227, 0.433, 2.854), (0.227, 0.583, 2.862))
    box(mesh, "graphite", (-0.194, 0.453, 2.863), (0.194, 0.562, 2.865))
    for sign in (-1, 1):
        x = 0.856 * sign
        box(mesh, "red", (x - 0.108, 0.474, 2.854), (x + 0.108, 0.516, 2.86))
    return mesh


def wheel():
    """Reusable wheel with tread blocks and a seven-panel cover on the +X face."""
    mesh = defaultdict(list)

    def polar(x, radius, angle):
        return (x, radius * math.cos(angle), radius * math.sin(angle))

    profile = [(-0.16, 0.285), (-0.16, 0.393), (-0.116, 0.425),
               (0.115, 0.425), (0.159, 0.393), (0.16, 0.29)]
    count = 42
    for i in range(count):
        a, b = math.tau * i / count, math.tau * (i + 1) / count
        normal = (0, math.cos(a), math.sin(a))
        for (x, r), (y, s) in zip(profile, profile[1:]):
            panel(mesh, "rubber", [polar(x, r, a), polar(y, s, a),
                                   polar(y, s, b), polar(x, r, b)],
                  (r - s, *normal[1:]))
        for side in (-1, 1):
            panel(mesh, "rubber", [(side * 0.156, 0, 0), polar(side * 0.156, 0.305, a),
                                   polar(side * 0.156, 0.305, b)], (side, 0, 0))
        # Alternating shoulder blocks break up the silhouette as the tire rolls.
        shift = (i % 2 - 0.5) * 0.028
        panel(mesh, "rubber", [polar(-0.116 + shift, 0.425, a),
                               polar(-0.116 + shift, 0.432, b - 0.045),
                               polar(0.116 + shift, 0.432, b - 0.015),
                               polar(0.116 + shift, 0.425, a + 0.03)], normal)
    for i in range(7):
        a = math.tau * i / 7
        for radius, outer, delta, depth in [(0.09, 0.303, 0.422, 0.161),
                                            (0.067, 0.316, 0.126, 0.167)]:
            panel(mesh, "graphite", [polar(depth, radius, a - delta),
                                     polar(depth + 0.008, outer, a - delta),
                                     polar(depth + 0.008, outer, a + delta),
                                     polar(depth, radius, a + delta)], (1, 0, 0))
        panel(mesh, "graphite", [(0.174, 0, 0), polar(0.174, 0.072, a),
                                 polar(0.174, 0.072, a + math.tau / 7)], (1, 0, 0))
    return mesh


def write_truck(path):
    """Pack independent triangle lists as a GLB. No online references or binary inputs."""
    data = bytearray()
    materials, views, accessors, meshes = [], [], [], []
    root = {"name": "Cybertruck", "children": []}
    nodes = [root]
    for name, (rgb, metallic, roughness, emission) in SURFACES.items():
        materials.append({"name": name, "emissiveFactor": emission,
                          "pbrMetallicRoughness": {"baseColorFactor": [*rgb, 1],
                                                   "metallicFactor": metallic,
                                                   "roughnessFactor": roughness}})

    def attribute(vectors, bounds=False):
        start = len(data)
        for vertex in vectors:
            data.extend(struct.pack("<fff", *vertex))
        accessor = {"bufferView": len(views), "componentType": 5126,
                    "count": len(vectors), "type": "VEC3"}
        if bounds:
            accessor["min"] = list(map(min, zip(*vectors)))
            accessor["max"] = list(map(max, zip(*vectors)))
        views.append({"buffer": 0, "byteOffset": start, "byteLength": len(data) - start})
        accessors.append(accessor)
        return len(accessors) - 1

    for mesh in (body(), wheel()):
        primitives = []
        for colour, verts in mesh.items():
            positions, normals = zip(*verts)
            attrs = {"POSITION": attribute(positions, True), "NORMAL": attribute(normals)}
            primitives.append({"attributes": attrs, "material": list(SURFACES).index(colour)})
        meshes.append({"primitives": primitives})
    root["children"].append(len(nodes))
    nodes.append({"name": "Coachwork", "mesh": 0})
    for side, name in [(-1, "Left"), (1, "Right")]:
        for z, axle in zip(AXLES, ["Front", "Rear"]):
            root["children"].append(len(nodes))
            nodes.append({"name": f"Wheel_{axle}_{name}", "translation": [side * 0.902, 0.432, z],
                          "children": [len(nodes) + 1]})
            # Half turn the left wheel in its pivot so the hub faces outward on both sides.
            nodes.append({"mesh": 1, "rotation": [0, 1, 0, 0] if side < 0 else [0, 0, 0, 1]})
    doc = {"asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}],
           "nodes": nodes, "meshes": meshes, "materials": materials, "accessors": accessors,
           "bufferViews": views, "buffers": [{"byteLength": len(data)}]}
    text = json.dumps(doc, separators=(",", ":")).encode("ascii")
    text += b" " * (-len(text) % 4)
    path.write_bytes(struct.pack("<4sIII4s", b"glTF", 2, 28 + len(data) + len(text),
                                 len(text), b"JSON") + text +
                     struct.pack("<I4s", len(data), b"BIN\0") + data)
