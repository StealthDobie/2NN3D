## Asset generation

`gen_assets.py` puts the terrain colour into `textures/terrain.pack` using the
[shared pack writer](../../../tools/asset_pack.py). Pack generation is reproducible
with the same Python and zlib versions.

`gen_assets.py` writes the crate, the rover, the heightfield, the terrain colour, and the sky faces into `../assets`. Output is deterministic. The height image is 65 pixels square with byte 255 meaning 6 metres, matching `DEMO_TERRAIN_CELL_M` and `DEMO_HEIGHT_SCALE_M` in `demo.c`.

### Alpine shoreline

Run `python3 examples/rover/tools/gen_assets.py` from the repository root to
regenerate `assets/meshes/shoreline.glb` and `assets/textures/alpine.png`.
The terrain colour and the roots of each plant follow the same quantised
height samples and triangle diagonal as the practice course. Steep slopes
expose gravel through the moss. These are original procedural assets under
the repository licence. Generation needs only the Python standard library.

For a separate scene with a flat ground plane, run the standalone tool.

```sh
python3 tools/shoreline.py alpine.glb --seed 72 --trees 32 --clearance 10 --scale 0.9
```

The seed controls the shapes and layout. Trees are counted per bank with an
additional strip at the far end. Clearance offsets the bank centres in metres
and scale affects the trees and rocks. To fit another heightfield, call
`write_shoreline(path, ground)` with a function returning metres above the
origin at `ground(x, z)`. Place the result at the origin, Y up, facing down
the negative Z axis.

The [shoreline generator](../../../tools/shoreline.py) adds individual
forked boughs to nearby firs. Distant trees use less geometry. Use
`margins=points` to plant up to 64 extra clumps of sedges and granite.
Supply an iterable of `(x, z)` pairs in metres at the water line, leaving
room for vehicles and gameplay objects. The standalone tool omits those
patches because it has no water plane.

The three opaque nodes group firs and sedges, granite, and distant ridges.
Each has an sRGB colour map, a tangent-space normal map and a linear map
with occlusion in red, roughness in green and metalness in blue. The same
relief field shapes the colour, roughness and normals, so bark grooves,
fissures and strata line up under changing light. The scenery supplies no
collision geometry.

### Supply your own maps

The optional `--maps` directory overrides one or more surfaces. Only this
mode requires Pillow. Use lowercase filenames and replace `granite` with
`fir` or `ridgeline` for the other surfaces. Unspecified surfaces keep their
procedural textures.

```sh
python3 tools/shoreline.py alpine.glb --maps my-maps
```

| Filename | Content |
| --- | --- |
| `granite_basecolor.png` | Required RGB colour, sRGB |
| `granite_orm.png` | Linear RGB with occlusion, roughness and metalness in that order |
| `granite_normal.png` | Optional linear RGB tangent-space normal, +Y up |

For separate channels, replace `granite_orm.png` with all three linear grayscale
files `granite_occlusion.png`, `granite_roughness.png` and `granite_metal.png`.
Use single-frame 8-bit PNGs without alpha and keep only maps in the folder.
Each surface needs matching dimensions up to 4096 pixels per axis. All maps
together must fit 64 MiB when decoded to RGBA8. The tool preserves the UVs
and sample values. For the fir group the bottom fifth of the
atlas holds bark. The rightmost 9% of the foliage region holds golden
sedge tips. A replacement set without a normal map uses geometric normals.
