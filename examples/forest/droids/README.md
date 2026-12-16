# Decorative survey robots

Both static mesh conversions use existing [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/)
models. The original asset pages and the Space Kit archive license identify the authors and terms.

- `crawler.npz` uses Kenney's four-wheel `rover.glb` from
  [Space Kit 2.0](https://kenney.nl/assets/space-kit), under Models/GLTF format.
- `hover.npz` uses Quaternius's EyeDrone from the
  [Sci-Fi Essentials Kit](https://quaternius.com/packs/scifiessentialskit.html).
  The source is the [GLB distributed by Touhid-HZ](https://github.com/Touhid-HZ/shooter-asset-library/blob/1009454e3be1490de7e25a14191a3f3248b06a6d/assets/sci-fi/q-scifi-ess-enemy-eyedrone.glb).

To regenerate with Python, NumPy and Pillow, run from this directory

    python export.py /path/to/rover.glb /path/to/q-scifi-ess-enemy-eyedrone.glb

The converter extracts the unanimated mesh, samples base colour at the vertices,
and normalizes the bounds to one unit wide, Y up with the lowest point at zero.
The arrays contain positions (`points`), vertex normals (`normals`), triangle
indices (`faces`) and sRGB vertex colours (`color`). The supplied files have
172 and 3,530 triangles respectively.

Source SHA-256 checksums in the same order

    9784549775017e540ab84e6fc0eb8a1902dbeff9ba4285cecb97c086d2937fa5
    8fb9654c7d22dd89e40d3d1fc8d3a2d79143ecec1b266047d4653510dbd3fc7b
