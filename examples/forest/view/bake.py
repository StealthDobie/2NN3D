"""Repack the two known runtime exports into a static, camera-relative draw buffer."""
import json
from pathlib import Path
import shutil
import struct
import sys

import numpy as np
from PIL import Image


def read_mesh(directory):
    # The supplied GLB has consecutive, tightly packed streams in its first primitive.
    data = (directory / 'blaster-c.glb').read_bytes()
    size, = struct.unpack_from('<I', data, 12)
    doc = json.loads(data[20:20+size])
    blob = memoryview(data)[28+size:]

    def read(index):
        attr = doc['accessors'][index]
        view = doc['bufferViews'][attr['bufferView']]
        start = view.get('byteOffset', 0)
        dtype = {5123: '<u2', 5126: '<f4'}[attr['componentType']]
        values = np.frombuffer(blob[start:start+view['byteLength']], dtype)
        return values.reshape(attr['count'], -1)

    vertices = np.zeros((len(read(0)), 12), '<f4')
    vertices[:, :3] = read(0)
    vertices[:, 3:6] = read(1)
    vertices[:, 6:8] = read(3)
    palette = np.asarray(Image.open(directory / 'colormap.png').convert('RGB'))
    pixels = (read(3)[:, ::-1]*512).astype(int)
    vertices[:, 8:11] = palette[pixels[:, 0], pixels[:, 1]] / 255
    vertices[:, 11] = 22
    mesh = vertices[read(4).flatten()]
    mesh[:, :3] = mesh[:, :3]*.462 + [.009, -.037, -.057]
    mesh[:, 8:11] = np.where((mesh[:, 8] > .8)[:, None], [.275, .31, .325],
                             np.where((mesh[:, 8] < .28)[:, None], [.165, .16, .15],
                                      mesh[:, 8:11]*[.94, .83, .68]))
    # A shared planar projection across coplanar triangles keeps wear off internal diagonals.
    # Keep the coordinates in metres so narrow and broad panels show equal border widths.
    faces = mesh.reshape(-1, 3, 12)
    groups = {}
    for face in faces:
        n = face[0, 3:6]
        key = tuple(np.round(np.r_[n, n @ face[0, :3]], 4))
        groups.setdefault(key, []).append(face)
    for group in groups.values():
        n = group[0][0, 3:6]
        axis = np.eye(3)[np.argmin(abs(n))]
        u = np.cross(axis, n)
        u /= np.linalg.norm(u)
        basis = np.column_stack((u, np.cross(n, u)))
        coords = np.concatenate(group)[:, :3] @ basis
        for face in group:
            face[:, 6:8] = face[:, :3] @ basis - coords.min(0)
            # Reuse the colour channels for panel dimensions and a palette selector.
            face[:, 10] = face[:, 9]
            face[:, 8:10] = np.ptp(coords, axis=0)
    return mesh


def bake(city, kit, output):
    chunks = []
    if city:
        packed = np.fromfile(city / 'pulse.bin', '<f4')
        sections = json.loads((city / 'pulse.json').read_text())
        for key in ('steady', 'hand'):
            start, size = sections[key]
            part = packed[start:start+size].reshape(-1, 12).copy()
            tag = part[:, 11]
            part[:, 11] = np.where(tag == 17, 20, np.where(tag == 11, 23, 21))
            chunks.append(part)
    chunks.append(read_mesh(kit))
    vertices = np.concatenate(chunks)
    a, b, c = .245, -.097, .108
    yaw = np.array([[np.cos(a), 0, -np.sin(a)], [0, 1, 0], [np.sin(a), 0, np.cos(a)]])
    pitch = np.array([[1, 0, 0], [0, np.cos(b), np.sin(b)], [0, -np.sin(b), np.cos(b)]])
    roll = np.array([[np.cos(c), np.sin(c), 0], [-np.sin(c), np.cos(c), 0], [0, 0, 1]])
    rotation = yaw @ pitch @ roll
    vertices[:, :3] = vertices[:, :3] @ rotation + [.243, -.148, -.565]
    # The public variant enters from the bottom of the viewport without
    # relying on the optional hand meshes to obscure its lower edge.
    if not city:
        vertices[:, 1] -= .054
        vertices[:, 2] += .037
    vertices[:, 3:6] = vertices[:, 3:6] @ rotation
    unique, indices = np.unique(vertices, axis=0, return_inverse=True)
    np.savez_compressed(output / 'hands.npz', vertices=unique.astype('<f4'),
                        indices=indices.astype('<u4').reshape(-1))
    if city:
        shutil.copyfile(city / 'fp-gloves.jpg', output / 'hands.jpg')
    else:
        Image.new('RGB', (2, 2), 'white').save(output / 'hands.jpg')


if __name__ == '__main__':
    out = Path(sys.argv[3])
    out.mkdir(parents=True, exist_ok=True)
    city = Path(sys.argv[1]) / 'public/assets/city' if sys.argv[1] != '-' else None
    bake(city, Path(sys.argv[2]), out)
