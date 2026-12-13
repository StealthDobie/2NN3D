# Simple Skin

[Marco Hutter](https://github.com/javagl/), 2017. The [model's own page](https://github.com/KhronosGroup/glTF-Sample-Assets/blob/e124e8d8d7330a5372bc2b4d00d39a4a9d7997ea/Models/SimpleSkin/README.md#legal) credits all work to Marco Hutter and specifies [Creative Commons Zero v1.0 Universal (CC0-1.0)](https://creativecommons.org/publicdomain/zero/1.0/legalcode). `UPSTREAM.md` preserves that notice byte for byte.

The [original model directory](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/e124e8d8d7330a5372bc2b4d00d39a4a9d7997ea/Models/SimpleSkin/glTF) is pinned to KhronosGroup/glTF-Sample-Assets commit `e124e8d8d7330a5372bc2b4d00d39a4a9d7997ea`. Append each filename below to the [raw directory](https://raw.githubusercontent.com/KhronosGroup/glTF-Sample-Assets/e124e8d8d7330a5372bc2b4d00d39a4a9d7997ea/Models/SimpleSkin/glTF/). The original .gltf and four external buffers total 3,242 bytes. This sample is supplied in .gltf form. No conversion, Blender export or Git LFS is involved.

| Original file | Git blob SHA-1 |
| --- | --- |
| [SimpleSkin.gltf](https://raw.githubusercontent.com/KhronosGroup/glTF-Sample-Assets/e124e8d8d7330a5372bc2b4d00d39a4a9d7997ea/Models/SimpleSkin/glTF/SimpleSkin.gltf) | `1d586df94521220f0e63d108ea5bb8d8eb3bfd5d` |
| [SimpleSkin_geometry.bin](https://raw.githubusercontent.com/KhronosGroup/glTF-Sample-Assets/e124e8d8d7330a5372bc2b4d00d39a4a9d7997ea/Models/SimpleSkin/glTF/SimpleSkin_geometry.bin) | `15375c4a2f1d4aee53d1517fc644669c5e1d29ed` |
| [SimpleSkin_skinningData.bin](https://raw.githubusercontent.com/KhronosGroup/glTF-Sample-Assets/e124e8d8d7330a5372bc2b4d00d39a4a9d7997ea/Models/SimpleSkin/glTF/SimpleSkin_skinningData.bin) | `fd0c16505314f10b917a25a5e52e3c42722153d0` |
| [SimpleSkin_inverseBindMatrices.bin](https://raw.githubusercontent.com/KhronosGroup/glTF-Sample-Assets/e124e8d8d7330a5372bc2b4d00d39a4a9d7997ea/Models/SimpleSkin/glTF/SimpleSkin_inverseBindMatrices.bin) | `5af0b5ecbf8eaa6aa5759d4866bfd33b14f30c07` |
| [SimpleSkin_animation.bin](https://raw.githubusercontent.com/KhronosGroup/glTF-Sample-Assets/e124e8d8d7330a5372bc2b4d00d39a4a9d7997ea/Models/SimpleSkin/glTF/SimpleSkin_animation.bin) | `ff550c6f76dc67961d2080d360a79cde6937c52a` |

The local `SimpleSkin.gltf` removes spaces on six blank lines and ends with a newline
(Git blob `9f1dd9934a92dd67c13fbdf1dc5889bad3b912a1`). All four binary buffers match the originals.
At load time the importer supplies missing plane normals and normalizes the rounded rotation keys.
The GPU harness tints this same strip red over the test floor.
