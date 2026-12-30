# Spaceship

Fly the six-gate course on desktop or in a browser. Hold W to cross the first gate,
then steer right and climb toward the second. Press R for a fresh start.

## Run from this checkout

Build from the repository root and launch the native flight example.

```sh
cmake -S . -B build
cmake --build build --target spaceship
./build/examples/spaceship/spaceship
```

For a local browser build, activate the Emscripten SDK first.

```sh
emcmake cmake -S . -B build-web -DCMAKE_BUILD_TYPE=Release
cmake --build build-web --target spaceship
python3 -m http.server 8000 --bind 127.0.0.1 --directory build-web/examples/spaceship
```

Open [Spaceship](http://127.0.0.1:8000/spaceship.html) and focus the canvas.

| Flight control | Keyboard or mouse | Xbox layout |
| --- | --- | --- |
| Accelerate or reverse | W or S | Right stick forward or back |
| Brake | S | Left trigger |
| Steer and pitch | A/D and Up/Down, or drag | Left stick |
| Rise and descend | Space or Q | Right or left bumper |
| Boost | Shift | A |
| Switch chase distance | C | X |
| Reset the flight and gates | R | B |
| Preview the next crosswind curve | F2 | |
| Switch between filtered and nearest shadows | F3 | |

The HUD and window title show speed and checkpoint progress. Fly through the six gates in
order. The tail follows airflow. Switching chase distance plays a short cue if an audio
device is available. Run `spaceship --grayscale` for the monochrome view.

Run `spaceship --gate-lights` to illuminate the course with 48 blue point lights, eight
around each checkpoint. Add `--self-test` to check the flight and report how many
candidate lights reached the exact sphere test on the last frame.

The [route, meshes, shader and camera cue](assets/README.md) ship beside the executable. The web build
packs them in `spaceship.data`. Serve it alongside the HTML, JavaScript and WebAssembly files.

## Test Spaceship

Run all application checks from a native build with tests enabled. The
windowed checks use the same game entry point as interactive flight.

```sh
cmake --build build
ctest --test-dir build --output-on-failure -R '^spaceship_'
```

The [test guide](../../tests/README.md#spaceship-application-checks) covers these checks
and the browser test of the local WebAssembly build.

## Browser flight chart

Build the optional chart with Emscripten and serve the output from localhost or HTTPS.

```sh
emcmake cmake -S . -B build-chart -DCMAKE_BUILD_TYPE=Release -DSPACESHIP_WEB_CHART=ON
cmake --build build-chart --target spaceship
python3 -m http.server 8000 --bind 127.0.0.1 --directory build-chart/examples/spaceship
```

Open [the WebGPU chart](http://127.0.0.1:8000/spaceship.html?render=chart-gpu)
or [the WebGL 2 chart](http://127.0.0.1:8000/spaceship.html?render=chart-gl).
The main camera stays on WebGL 2. The chart starts on WebGL 2 while WebGPU
initializes, and returns to it if the device is lost. The regular URL leaves the chart off.

The overhead view follows the displayed ship, with the negative Z axis pointing up.
The white arrow tracks heading. Amber marks the next gate, blue marks later gates
and green marks completed gates. The caption gives range and the vertical correction
to the next center in metres. The chart hides on a small canvas to avoid covering the controls.

Run the browser check with Python Playwright and WebGPU-capable Chrome.

```sh
python3 -B examples/spaceship/tests/chart.py build-chart/examples/spaceship --frames 180
```

The check compares the inset pixels, verifies the surrounding game survived the blit
and flies through the first checkpoint. It also forces device loss, transfer failure
and adapter refusal. Optional `--frames` reports game callback intervals
at launch. These include display pacing and cannot isolate GPU cost.
