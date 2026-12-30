# Compiling game assets

## Individual meshes and images

Use a native C11 compiler and a dedicated build
directory. The headless source reader uses the same OBJ parser and image
decoder as the game. The command writes a new file and refuses to overwrite it.

```sh
cmake -S . -B build/host -DNN3D_HEADLESS=ON -DNN3D_BUILD_TESTS=OFF -DNN3D_BUILD_EXAMPLES=OFF
cmake --build build/host --target nn3d_asset_source
build/host/nn3d_asset_source mesh examples/spaceship/assets/meshes/hull.obj build/hull.raw
build/host/nn3d_asset_source texture tests/gpu/assets/white.ppm build/white.raw
```

These intermediate buffers target little-endian systems with IEEE binary32 floats.
For meshes, the first two 32-bit counts describe vertices and indices. The payload
contains the vertex records followed by 32-bit indices. Images start with width
and height and store bottom-first RGBA8 pixels, ready for upload.
