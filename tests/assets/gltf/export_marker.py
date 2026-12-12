"""Run with the checked-in Blender file. See README.md for the headless command."""

from pathlib import Path

import bpy

bpy.ops.export_scene.gltf(
    filepath=str(Path(bpy.data.filepath).with_suffix(".glb")),
    export_format="GLB",
    export_animations=False,
    export_tangents=True,
    export_yup=True,
)
