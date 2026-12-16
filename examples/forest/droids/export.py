"""Convert the two specific source GLBs to unrigged, vertex-coloured mesh arrays."""
from io import BytesIO
import json
from pathlib import Path
import struct
import sys

import numpy as np
from PIL import Image


def export(name, source):
    glb = source.read_bytes()
    length, = struct.unpack_from("<I", glb, 12)
    doc = json.loads(glb[20:20+length])
    binary = memoryview(glb)[28+length:]

    def view(index):
        info = doc["bufferViews"][index]
        start = info.get("byteOffset", 0)
        return binary[start:start + info["byteLength"]]

    def read(index):
        a = doc["accessors"][index]
        dtype = {5123: "<u2", 5125: "<u4", 5126: "<f4"}[a["componentType"]]
        return np.frombuffer(view(a["bufferView"]), dtype, offset=a.get("byteOffset", 0)
                             ).reshape(a["count"], -1)

    vertices, normals, faces, colors = [], [], [], []
    # Mesh-local positions are already in the bind pose, Y up, for both exports.
    assert len(doc["meshes"]) == 1
    for prim in doc["meshes"][0]["primitives"]:
        attr = prim["attributes"]
        ids, remap = np.unique(read(prim["indices"]).ravel(), return_inverse=True)
        faces.append(remap.reshape(-1, 3) + sum(map(len, vertices)))
        vertices.append(read(attr["POSITION"])[ids])
        normals.append(read(attr["NORMAL"])[ids])
        pbr = doc["materials"][prim["material"]]["pbrMetallicRoughness"]
        if "baseColorTexture" in pbr:
            image_id = doc["textures"][pbr["baseColorTexture"]["index"]]["source"]
            image = Image.open(BytesIO(view(doc["images"][image_id]["bufferView"])))
            uv = read(attr["TEXCOORD_0"])[ids] % 1.0
            x, y = (uv * image.size).astype(int).T
            colors.append(np.asarray(image.convert("RGB"))[y, x] / 255)
        else:
            linear = np.array(pbr["baseColorFactor"][:3])
            srgb = np.where(linear < .0031308, linear*12.92, 1.055*linear**(1/2.4)-.055)
            colors.append(np.tile(srgb, (len(ids), 1)))

    p = np.concatenate(vertices)
    lower, upper = p.min(0), p.max(0)
    center = (lower+upper)*.5
    center[1] = lower[1]
    p = (p-center)/(upper[0]-lower[0])
    n = np.concatenate(normals)
    n /= np.linalg.norm(n, axis=1, keepdims=True)
    c = np.concatenate(colors)
    f = np.concatenate(faces)
    assert np.isfinite(p).all() and np.isfinite(n).all()
    assert f.min() == 0 and f.max() == len(p)-1 and n.shape == p.shape == c.shape
    np.savez_compressed(Path(__file__).parent / f"{name}.npz", points=p.astype("<f4"),
                        normals=n.astype("<f4"), faces=f.astype("<u4"), color=c.astype("<f4"))


if __name__ == "__main__":
    export("crawler", Path(sys.argv[1]))
    export("hover", Path(sys.argv[2]))
