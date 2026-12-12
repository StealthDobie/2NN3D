# glTF fixtures

[Box.glb](Box.glb) is the unmodified [Box sample](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/Box)
from the Khronos glTF Sample Assets. © 2017 Cesium. [Creative Commons Attribution 4.0 International](https://creativecommons.org/licenses/by/4.0/).
One matrix parent places a single red mesh with 24 vertices and 36 indices.

The [trail marker](marker.blend), its [binary export](marker.glb), and the generated
fixtures below are original [nn3d assets](https://github.com/StealthDobie/2NN3D/tree/main/tests/assets/gltf)
by the nn3d contributors under the [MIT licence](../../../LICENSE). The post and panel
form a hierarchy with two nodes, two meshes, seven triangle primitives and four materials.

Re-export with Blender 5.3.1 from the repository root, then copy the result into the game.

```sh
blender -b tests/assets/gltf/marker.blend --python-exit-code 1 --python tests/assets/gltf/export_marker.py
python3 examples/rover/tools/gen_assets.py
```

[make_fixtures.py](make_fixtures.py) generates `pair.gltf`, its relative `pair.bin`
and [four texels.png](four%20texels.png), and the two [fuzz seeds](../../fuzz/corpus/gltf/).
The triangle uses a data URI. The block packages the [GPU occluder](../../gpu/assets/block.obj)
and the same four texels into a GLB. Rebuild them with
`python3 tests/assets/gltf/make_fixtures.py`. Check the exports in the
[Khronos validator](https://github.khronos.org/glTF-Validator/).
