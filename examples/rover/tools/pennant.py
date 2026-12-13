"""Author a two-joint course flag in glTF 2.0, in metres and seconds."""

import base64
import json
import math
import struct


def write_pennant(path):
    data = bytearray()
    views = []
    accessors = []

    def stream(rows, kind, component=5126, **bounds):
        """One tightly packed view per accessor, four-byte aligned."""
        start = len(data)
        code = {5121: "B", 5126: "f"}[component]
        for row in rows:
            data.extend(struct.pack("<" + code * len(row), *row))
        views.append({"buffer": 0, "byteOffset": start, "byteLength": len(data) - start})
        accessors.append({"bufferView": len(views) - 1, "type": kind, "count": len(rows),
                          "componentType": component, **bounds})
        return len(views) - 1

    # Join the grounded shaft to a bright swallowtail above the flex point.
    pivot = 1.0
    outline = [(-0.05, -0.05), (0.05, -0.05), (0.05, pivot), (-0.05, pivot),
               (0.05, 2.2), (-0.05, 2.2), (0.05, 1.55), (1.1, 1.55),
               (0.8, 1.875), (1.1, 2.2)]
    front = [(0, 1, 2), (0, 2, 3), (3, 2, 4), (3, 4, 5), (6, 7, 8), (6, 8, 4), (4, 8, 9)]
    corners = [outline[i] for face in front for i in (*face, *reversed(face))]
    positions = [(x, y, 0) for x, y in corners]
    attributes = {
        "POSITION": stream(positions, "VEC3", min=list(map(min, zip(*positions))),
                           max=list(map(max, zip(*positions)))),
        "JOINTS_0": stream([(0, 1, 0, 0)] * len(corners), "VEC4", 5121),
        "WEIGHTS_0": stream([(1, 0, 0, 0) if y <= pivot else (0, 1, 0, 0)
                             for _, y in corners], "VEC4"),
    }
    binds = stream([(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, -y, 0, 1)
                    for y in (0, pivot)], "MAT4")
    times = stream([(0,), (0.6,), (1.2,), (1.8,), (2.4,)], "SCALAR", min=[0], max=[2.4])
    def clip(name, degrees):
        angles = [math.radians(a) / 2 for a in degrees]
        rotations = stream([(0, 0, math.sin(a), math.cos(a)) for a in angles], "VEC4")
        return {
            "name": name,
            "samplers": [{"input": times, "output": rotations, "interpolation": "LINEAR"}],
            "channels": [{"sampler": 0, "target": {"node": 2, "path": "rotation"}}],
        }

    sway = clip("Sway", (0, 26, 0, -26, 0))
    gust = clip("Gust", (-20, -55, -15, 35, -20))
    travel = stream([(x, 0, 0) for x in (0, 0.8, 0, -0.8, 0)], "VEC3")
    gust["samplers"].append({"input": times, "output": travel, "interpolation": "LINEAR"})
    gust["channels"].append({"sampler": 1, "target": {"node": 1, "path": "translation"}})
    doc = {
        "asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0, 1]}],
        "nodes": [{"mesh": 0, "skin": 0}, {"children": [2]}, {"translation": [0, pivot, 0]}],
        "meshes": [{"primitives": [{"attributes": attributes, "material": 0}]}],
        "materials": [{"pbrMetallicRoughness": {"baseColorFactor": [0.05, 0.95, 1, 1]}}],
        "skins": [{"joints": [1, 2], "inverseBindMatrices": binds}],
        "animations": [sway, gust],
        "buffers": [{"byteLength": len(data), "uri": "data:application/octet-stream;base64,"
                     + base64.b64encode(data).decode()}],
        "bufferViews": views, "accessors": accessors,
    }
    path.write_bytes((json.dumps(doc, indent=2) + "\n").encode("ascii"))
