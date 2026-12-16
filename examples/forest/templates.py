"""Run with Blender 5.2, passing the generator checkout after --."""
import random
import sys
from pathlib import Path

import bpy
import numpy as np

sys.path.insert(0, str(Path(sys.argv[-1]) / "pipeline"))
import world_blender as world

random.seed(420)
data = {}
for key in ("fir", "stone", "block"):
    geometry = world.Geometry()
    if key == "fir":
        world.fir(geometry, 1, .36, False)
    elif key == "stone":
        world.boulder(geometry, (0, 0, 0), 1, False)
    else:
        geometry.box((0, 0, 0), (1, 1, 1), world.ROCK, bevel=0)
    mesh = bpy.data.meshes.new(key)
    mesh.from_pydata(geometry.points, [], geometry.faces)
    mesh.calc_loop_triangles()
    faces = np.array([tuple(t.vertices) for t in mesh.loop_triangles], dtype="<u4")
    p = np.asarray(geometry.points)[:, [0, 2, 1]]
    p[:, 2] *= -1
    data[key] = p.astype("<f4")
    data[key + "_faces"] = faces
    data[key + "_colors"] = np.asarray(geometry.colors, "<f4").reshape(-1, 4)[:, :3]
np.savez_compressed(Path(__file__).parent / "assets" / "templates.npz", **data)
