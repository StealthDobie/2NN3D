`gen_assets.py` writes the crate, the rover, the heightfield, the terrain colour, and the sky faces into `../assets`. Output is deterministic. The height image is 65 pixels square with byte 255 meaning 6 metres, matching `DEMO_TERRAIN_CELL_M` and `DEMO_HEIGHT_SCALE_M` in `demo.c`.

## Matched native replays

Use a fresh native build in a Git checkout with a display, Python 3.8+ and Git.
From the repository root, run

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target rover
python3 examples/rover/tools/compare.py build/pair --record build/examples/rover/rover
python3 examples/rover/tools/compare.py build/pair
```

The first Python command creates a **new** directory with `color.json`, `grayscale.json`
and their matching P6 `.ppm` captures. It refuses to overwrite an existing directory.
The second command checks those files again without launching Rover. Both print JSON
on success and exit nonzero on mismatch before printing comparative measurements.

Each JSON file has a `run` object with `version` 1. The only field allowed to change
is the declared `variable`, `grayscale`, from false to true. The runner records the
checkout revision at run time (including Git's tracked dirty marker), the actual
executable SHA-256, build configuration, native target, GL device, drawable size,
vsync, course, asset digests, initial scene hash, controller and camera tuning,
ordered action IDs, fixture digest, capture tick and measurement window.
Rebuild after changing source. The checkout revision alone cannot identify a stale binary.

The route is the 300 fixed ticks from `tests/replay/push-jump.nnrp` on Rover's course.
Fixture slots for forward, strafe and jump map to Rover IDs `[0, 1, 5]` for axes
and presses. Absolute yaw sets heading. Negative pitch lifts the chase boom above
its minimum. The v1 replay bytes stay unchanged.

`gameplay_hashes` records body poses, velocities and ground flags at every tick.
`measurements` covers the last 120 frames in the engine's performance history.
`tick_through_swap_ns` gives median, nearest-rank p99 and worst wall time from
one fixed tick through rendering and window swap, including any vsync wait.
This measures host elapsed time. `scene_draw_calls` totals scene and post-process
submissions over that window, excluding HUD. Capture readback and hashing happen
outside the timer. The runner checks each capture SHA-256 and dimensions, then
counts changed RGB pixels at tick 300. Interpret timings on the measured host.

Run `ctest --test-dir build -R rover_compare_test --output-on-failure` for the valid
pair and negative controls. The test swaps the first two action IDs without changing
their count, changes the initial scene or tuning, alters one gameplay hash and
truncates a capture in separate trials. It also removes required metadata from both
records or supplies a shared replay digest that differs from the local fixture.
Each must fail comparison. This GPU test
is available when CMake finds Python in a Git checkout.
