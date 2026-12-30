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
