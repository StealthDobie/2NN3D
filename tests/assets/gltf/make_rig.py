"""Build the project's two-joint triangle with deliberately unnormalized weights."""

import json
import struct
from pathlib import Path

HERE = Path(__file__).resolve().parent
DATA = bytearray()
VIEWS = []
ACCESSORS = []


def stream(rows, kind, code="f", **bounds):
    """One contiguous view and accessor per channel, all offsets aligned to four bytes."""
    start = len(DATA)
    for row in rows:
        DATA.extend(struct.pack("<" + code * len(row), *row))
    VIEWS.append({"buffer": 0, "byteOffset": start, "byteLength": len(DATA) - start})
    ACCESSORS.append({"bufferView": len(ACCESSORS), "type": kind, "count": len(rows),
                      "componentType": {"b": 5120, "B": 5121, "h": 5122, "H": 5123,
                                        "f": 5126}[code], **bounds})
    return len(ACCESSORS) - 1


def inverse(y):
    return (1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, -y, 0, 1)


def main():
    attributes = {
        "POSITION": stream([(0, 0, 0), (1, 0, 0), (0, 1, 0)], "VEC3",
                           min=[0, 0, 0], max=[1, 1, 0]),
        "JOINTS_0": stream([(0, 1, 0, 0)] * 3, "VEC4", "B"),
        "WEIGHTS_0": stream([(0.125, 0.375, 0, 0)] * 3, "VEC4"),
    }
    bind = stream([inverse(1), inverse(0)], "MAT4")
    times = stream([(0,), (1,)], "SCALAR", min=[0], max=[1])
    move = stream([(0, 0, 0), (2, 0, 0)], "VEC3")
    size = stream([(1, 1, 1), (2, 1, 1)], "VEC3")
    # The same opposite quarter turns, packed into every core glTF integer rotation format.
    turns = []
    for code, maximum in (("b", 127), ("B", 255), ("h", 32767), ("H", 65535)):
        half = round(maximum * 2 ** -0.5)
        z = -half if code.islower() else half
        turns.append(stream([(0, 0, 0, maximum), (0, 0, z, half)], "VEC4", code, normalized=True))
    doc = {
        "asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0, 1]}],
        "nodes": [{"mesh": 0, "skin": 0}, {"children": [2]}, {"translation": [0, 1, 0]}],
        "meshes": [{"primitives": [{"attributes": attributes}]}],
        "skins": [{"joints": [2, 1], "inverseBindMatrices": bind}],
        "animations": [{
            "samplers": [{"input": times, "output": move, "interpolation": "LINEAR"},
                         {"input": times, "output": size, "interpolation": "STEP"}],
            "channels": [{"sampler": 0, "target": {"node": 1, "path": "translation"}},
                         {"sampler": 1, "target": {"node": 2, "path": "scale"}}],
        }],
        "buffers": [{"byteLength": len(DATA), "uri": "rig.bin"}],
        "bufferViews": VIEWS, "accessors": ACCESSORS,
    }
    for rotation in turns:
        doc["animations"].append({
            "samplers": [{"input": times, "output": rotation, "interpolation": "LINEAR"}],
            "channels": [{"sampler": 0, "target": {"node": 2, "path": "rotation"}}],
        })
    (HERE / "rig.gltf").write_bytes((json.dumps(doc, indent=2) + "\n").encode("ascii"))
    (HERE / "rig.bin").write_bytes(DATA)


if __name__ == "__main__":
    main()
