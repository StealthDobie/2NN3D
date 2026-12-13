# Spaceship

[Play the full 2NN3D Spaceship Demo](https://nn3d-spaceship-test.splitdawig.chatgpt.site)
in a browser. The local example uses the same flight controls and six gate centers, with
procedural geometry sized for a small, repeatable engine check.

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

The window title shows speed and checkpoint progress. Fly through the six gates in order.

## Test Spaceship

The headless pilot test checks movement, steering, braking, gates, and reset. The native smoke
test holds thrust for 24 frames and checks that the renderer draws the hull.

```sh
cmake --build build --target spaceship spaceship_pilot_test
ctest --test-dir build --output-on-failure -R '^spaceship_'
```

The [test guide](../../tests/README.md#spaceship-application-checks) covers the signed-out check
against the public demo.
