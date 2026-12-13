# Neon hero assets

Spectral GT RS by JaronKBragg7337 is dedicated to the public domain under CC0 1.0.
[Original model and licence](https://github.com/JaronKBragg7337/spectral-gt-rs)

The derivative bundles eight materials, omits animation and internal geometry
including suspension hardware and cabin trim, simplifies geometry, and scales and
rotates the car to the existing player origin. The export retains the body shell,
headlight and taillight lenses, tires, rims, spokes, and visible brake discs and calipers.
To regenerate it, download the original `spectral_gt_rs_game_ready.glb` from
the source repository as `source.glb` in a scratch directory. The source SHA-256 is
`e7b7f0d9de0c3bc3897c8134b1ceae5631b1da2690d336df18c3ea82e7238c73`.
Run `python3 /path/to/neon_hero_car.py` with NumPy available. Copy its `car.glb`
output to `hero.glb`. The base glTF export needs no extension or external image.

# Reflection probe

Vignaioli Night by Greg Zaal, Poly Haven, CC0 1.0.
[Source HDRI](https://polyhaven.com/a/vignaioli_night)

The 1K Radiance HDR was resampled into six 192 × 192 cube faces by ../../tools/neon_probe.py.
The bake rolls off the strongest highlights into SDR, stores as sRGB JPEG,
and retains the relative contrast among lamp halos, walls and sky.
The faces are a distant environment approximation for material reflections.
