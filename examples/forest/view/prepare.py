"""Expand the supplied static camera-space mesh into nn3d vertex/index streams."""
from pathlib import Path
import shutil
import struct
import sys

import numpy as np


def prepare(output):
    source = Path(sys.argv[2]) if len(sys.argv)>2 else Path(__file__).parent
    output.mkdir(parents=True, exist_ok=True)
    with np.load(source / 'hands.npz') as data:
        vertices = data['vertices']
        indices = data['indices']
    with (output / 'hands.bin').open('wb') as stream:
        stream.write(struct.pack('<II', len(vertices), len(indices)))
        vertices.tofile(stream)
        indices.tofile(stream)
    shutil.copyfile(source / 'hands.jpg', output / 'hands.jpg')


if __name__ == '__main__':
    prepare(Path(sys.argv[1]))
