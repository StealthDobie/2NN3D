# Toy Car texture fixtures

The [Toy Car asset credits][credits] in Khronos glTF Sample Assets list Guido
Odendahl for the initial car model and Eric Chadwick for extensions and scene
composition, 2020. Both contributions are [CC0 1.0][cc0].

The engine harness draws a quad with these three unmodified files from the
[glTF directory][source]. Git blob identifiers record the exact versions.

[credits]: https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/ToyCar#legal
[cc0]: https://creativecommons.org/publicdomain/zero/1.0/
[source]: https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/ToyCar/glTF

| File | Encoding | Git blob SHA-1 |
| --- | --- | --- |
| ToyCar_basecolor.png | sRGB | 5b19eb959b4746127593eafd004ec915fd934f44 |
| ToyCar_normal.png | Linear | 1e55f7bb6face3bfa07c9a50f6fdcec14277a317 |
| ToyCar_occlusion_roughness_metallic.png | Linear | 446e68ee60e4993a5a09816a93db9bba19117a78 |

The shader reads roughness in green and metallic in blue. The red channel supplies
baked occlusion when the material has nonzero occlusion strength.
No glTF model or material extensions are imported.
