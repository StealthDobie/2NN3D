# Compiling game assets

## Individual meshes and images

Use a native C11 compiler, Python 3.9 or newer with zlib and a dedicated build
directory. The headless source reader uses the same OBJ parser and image
decoder as the game. The command writes a new file and refuses to overwrite it.

```sh
cmake -S . -B build/host -DNN3D_HEADLESS=ON -DNN3D_BUILD_TESTS=OFF -DNN3D_BUILD_EXAMPLES=OFF
cmake --build build/host --target nn3d_asset_source
python3 -B tools/compile_asset.py --reader build/host/nn3d_asset_source mesh examples/spaceship/assets/meshes/hull.obj build/hull.n3m
python3 -B tools/compile_asset.py --reader build/host/nn3d_asset_source texture tests/gpu/assets/white.ppm build/white.n3t
```

Load files with [compiled.h](../include/nn3d/compiled.h) on little-endian
targets with IEEE binary32 floats, including WebAssembly.

| Input | Loader | Upload | Release CPU storage |
| --- | --- | --- | --- |
| Triangle or quad OBJ | `compiled_mesh_load` | `mesh_upload` | `mesh_cpu_deinit` |
| 2D image | `compiled_image_load` | `texture_upload_rgba` | `compiled_image_deinit` |

Start with zeroed storage. Check each status, free decoded data even when an
upload fails, and retain the original colour space for textures. Image rows are
bottom-first to match `texture_load_2d`. Meshes retain positions, normals, UVs,
tangents, triangle order and 32-bit indices. The two arrays inflate separately.
The loader accepts up to 8,192 vertices, 32,768 indices or a 4,096 × 4,096 RGBA8
image. Each file carries a version, dimensions, byte counts and an Adler-32
checksum for accidental damage. Only ship assets produced by a trusted build.

The lossless compression applies to stored buffers. GPU storage uses the same
formats as the original loaders. Tiny OBJ files and already compressed textures
can be smaller in their source formats. Compare complete package sizes.

## KTX2 textures

Use the [Khronos KTX tools](https://github.com/KhronosGroup/KTX-Software/releases/tag/v4.4.2)
on the asset builder. With version 4.4.2 on PATH, compile an 8-bit PNG or a previously
encoded Basis Universal KTX2 to a new file. Use `--ktx /path/to/ktx` for a local tool.

```sh
python3 -B tools/compile_ktx.py --target lossless albedo.png albedo.ktx2
python3 -B tools/compile_ktx.py --target bc3 albedo.png desktop.ktx2
python3 -B tools/compile_ktx.py --target astc --space linear normal.png mobile.ktx2
python3 -B tools/compile_ktx.py --target etc-rgba source-basis.ktx2 web.ktx2
```

- `lossless` packs RGBA8 with zlib, verifies the checksum at load and uses the same
  hardware mip generation as an ordinary 2D upload. Choose it for exact 8-bit images.
  The decoded GPU allocation is unchanged. A small PNG may already be smaller.
- The other targets encode PNGs through UASTC by default. `--encode basis-lz` selects
  ETC1S. Existing Basis inputs must supply bottom-left orientation, straight alpha,
  BT.709 primaries and all mip levels. The offline step transcodes to BC3, ASTC 4×4
  or ETC2 RGBA. Each 4×4 block takes 16 bytes versus 64 for RGBA8. These codecs are
  lossy. Check representative frames and the total download before enabling a variant.
- PNGs default to sRGB. Use `--space linear` for numeric channels. The option assigns
  the encoding, so the input pixels must already use it. Basis inputs keep their encoding.

Pass a generated file and optional original image to `texture_load_ktx2`, or pass a
borrowed byte span to `texture_load_ktx2_memory` from [texture.h](../include/nn3d/texture.h).
For example, `texture_load_ktx2(&surface, "desktop.ktx2", "albedo.png", TEXTURE_SRGB)`.
The file loader tries the original if the file is missing or the format, transfer function
or device is unsupported. Check the returned status. Release a successful upload with
`texture_deinit`. Block data goes directly to the device without an RGBA copy.
No Basis library is required at runtime.

This path accepts the builder's single-image 2D subset on little-endian hosts, up to
4096 pixels per axis and 24 MiB per file. Block dimensions must be powers of two in
pixels. Row order must be bottom-first. Custom metadata, arrays, cubemaps, runtime
Basis transcoding and KTX2 embedded in glTF are outside this loader. Only ship
assets from a trusted build. See the [Rover example](../examples/rover/README.md#ktx2-rock-texture).
