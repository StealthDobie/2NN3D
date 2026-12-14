# Cybertruck Demo for WebGL 2

Open the built `cybertruck.html` locally. It embeds the engine, renderer, scenery,
vehicle, and controls. See [Drive.txt](Drive.txt) for the driving controls and
model axes. The two HTML entry points are identical. The legacy web build
remains available at `rover-classic.html` when the range is enabled.

## Build from the repository root

Use an activated Emscripten environment with SDL3, Ninja, Python with Pillow,
Node.js and Blender on PATH. The local inputs are the Orbit Rush checkout
(tested with `5320e8b1d19cb61935c4f9bcefccf745a3094bed`), the 420NN3D Asset
Generator and a trusted Cinderwake checkout with `src/decode.js` and
`src/import.wasm`. The build reads the private inputs and writes the outputs
under the ignored `build/` directory.

```sh
export CINDERWAKE_PATH=/path/to/Cinderwake
orbit=/path/to/orbit-rush
generator=/path/to/420NN3D-Asset-Generator
demo=examples/rover/cybertruck
python "$demo/make_props.py" "$generator" build/props
emcmake cmake -S . -B build/web -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DNN3D_ORBIT_ROOT="$orbit" -DNN3D_RANGE_PROPS="$PWD/build/props"
cmake --build build/web --target rover
```

The generator uses Blender to build the fir, boulders and trail marker, then
converts each to the engine's textured GLB format. To build the classic scene
on its own, omit `NN3D_ORBIT_ROOT` in a fresh build directory.

## Verify and export

The browser test needs Playwright and Chrome. The model exporter uses Node.js
24, Three.js 0.180.0 and `@napi-rs/canvas` 1.0.8. Install the Node dependencies
under the ignored build directory, or use equivalent local packages.

```sh
npm install --prefix build/tools playwright three@0.180.0 @napi-rs/canvas@1.0.8
export NODE_PATH="$PWD/build/tools/node_modules"
python "$demo/package_demo.py" "$generator" "$orbit" "$NODE_PATH/three" build
node "$demo/verify.cjs" build/Cybertruck/Cybertruck.html
```

The packaging step checks the named pivots, cover attachments and glass
materials. It exports the steel and satin black trucks and one separate
wheel, then verifies the ZIP at `build/Cybertruck-Demo.zip`. The standard
GLBs use tinted transparent panes. Use the files ending in `-2NN3D.glb`
with the engine's opaque glTF importer. Those use a baked colour palette.

The standalone wheel is the right front assembly. Mirror local X for the left
side. Spin about local X and steer about Y. The covers and shoulder tread are
geometry on the original four pivots, so wheel travel is shared.

### Studio scenes

Append `--studio` to the packaging command to render the exported models in
Blender 5.2 and include two packed scenes and six PNGs in the ZIP. The
studio uses Cycles, softboxes and a curved backdrop. Blender uses optical
transmission for the panes and emission for the lamp guides. The interactive
demo uses the current landscape for its reflections and lights.

To render one view, choose `hero`, `front`, `side`, `rear` or `wheel`. The last two
numbers are image width in pixels and the sample count.

```sh
blender --background --factory-startup --python-exit-code 1 \
  --python "$demo/studio.py" -- build/Cybertruck/Cybertruck.glb build/preview 1920 48 hero
```

## Contact and rendering

Orbit Rush supplies the connected terrain, vehicle dynamics and Three.js
rendering. The 2NN3D WebAssembly core provides the 120 Hz clock, glTF decoding
for trail props and terrain triangle queries. A moving 17 by 17 patch uses
the same metre grid as the nearest terrain mesh. Its Z axis is mirrored to
match the triangle split. The visible 432 mm tyre radius sets the pose at
each hub within the suspension stops.

The `#verify` URL fragment enables the test interface. The test drives through
all 24 gates. It evaluates the terrain triangles independently and compares
them with the engine height and the hub height minus tyre radius. It checks the
cover transforms, both finishes, wheel spin, steering, camera controls, reverse and pause,
and fails if the page requests network resources.
