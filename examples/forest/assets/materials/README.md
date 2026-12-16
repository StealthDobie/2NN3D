# Northfall material sources

These are the original 1K JPEG maps from Poly Haven. Each asset page lists the
[CC0 1.0 public domain dedication](https://polyhaven.com/license). File prefixes
below identify the source of all three maps in each set. Rows count from the top
of the stored images.

| Row | Column | Prefix | Poly Haven source | Artist credits | Tile width |
| --- | --- | --- | --- | --- | --- |
| 1 | 1 | gravel | [Gravel Road](https://polyhaven.com/a/gravel_road) | Amal Kumar | 2 m |
| 1 | 2 | bark | [Pine Bark](https://polyhaven.com/a/pine_bark) | Dimitrios Savva | 2 m |
| 1 | 3 | concrete | [Concrete Wall 004](https://polyhaven.com/a/concrete_wall_004) | Charlotte Baglioni, photography. Dario Barresi, processing. | 2 m |
| 2 | 1 | rock | [Mossy Rock](https://polyhaven.com/a/mossy_rock) | Rob Tuytel | 3 m |
| 2 | 2 | soil | [Forest Ground 04](https://polyhaven.com/a/forest_ground_04) | Rob Tuytel, photography and processing. Rico Cilliers, adjustments. | 3.15 m |
| 2 | 3 | loose | [Gravel Floor 02](https://polyhaven.com/a/gravel_floor_02) | Dimitrios Savva, photography. Jenelle van Heerden, processing. | 2 m |

Run `python pack.py OUTDIR` from this directory with Pillow installed. The script
packs two 3072 × 2048 PNG atlases without resizing or colour conversion.

- `material.png` contains diffuse RGB from `*_diff.jpg` and ambient occlusion in
  alpha from the red channel of `*_arm.jpg`.
- `detail.png` contains OpenGL tangent-space normal RGB from `*_nor_gl.jpg` and
  roughness in alpha from the green channel of `*_arm.jpg`. The blue metallic
  channel of the source ARM maps is unused.
