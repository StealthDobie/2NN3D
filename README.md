# nn3d

nn3d is a small C11 game engine for desktop and WebGL 2. It includes a scene graph, rigid-body physics on heightfields, chase and free-fly cameras, and configurable input bindings.

SDL3 handles windowing and input. The renderer uses calls shared by OpenGL 3.3 core and OpenGL ES 3.0 and selects the shader dialect at load time.

## Requirements

- CMake 3.16 or newer and a C11 compiler
- SDL3 (`brew install sdl3` on macOS, `libsdl3-dev` or a source build on Linux)
- Python 3, only to regenerate the rover assets

stb_image is vendored in `third_party/`.

## Build, run, test

```
cmake -S . -B build
cmake --build build
./build/examples/rover/rover
ctest --test-dir build --output-on-failure
```

For a headless build, configure with `cmake -S . -B build-headless -DNN3D_HEADLESS=ON`.
To skip window tests in a full build, run `ctest --test-dir build -LE gpu`.
To save a frame from the rover's native self-test, run `./build/examples/rover/rover --self-test frame.ppm`.
The [test guide](tests/README.md) covers the renderer checks and reference images.

Headless CTest also [checks generated scenes, physics drops and quaternion properties](tests/README.md#seeded-properties-and-obj-fuzzing).
OBJ data can be loaded from a path or a byte span with `mesh_cpu_parse_obj_buffer`. Saved inputs
can be read from memory with `replay_load_buffer`. The native Clang OBJ fuzz target is opt-in.

## Rover controls

| Input | Action |
| --- | --- |
| W A S D or arrows | Drive, or fly in free camera |
| Mouse | Look |
| Space | Jump, or rise in free camera |
| Left Ctrl | Descend in free camera |
| C | Switch between chase camera and free flight, with a short audio cue |
| F1 | Draw colliders |
| R | Reset |
| Esc | Quit |

## Layout

| Path | Contents |
| --- | --- |
| `include/nn3d/` | Public headers, one per module |
| `src/core/` | Math, scene, physics, terrain, camera, controller, input state, timestep, OBJ parsing. No SDL, no OpenGL |
| `src/platform/` | SDL3: window, host services, process entry point |
| `src/gfx/` | OpenGL: meshes, textures, shaders, skybox, renderer |
| `tests/` | Headless core tests and the engine GPU harness |
| `examples/rover/` | Rover driving game, course, and asset generator |
| `third_party/` | stb_image |

Three libraries come out of the build:

- `nn3d_core`: everything in `src/core`. Links only libm and stb_image.
- `nn3d`: the core plus the window and renderer.
- `nn3d_main`: the process entry point. It calls four functions the game defines.

Conventions: right-handed, Y up, local forward is -Z, positive yaw is counter-clockwise seen from above. Simulation runs on a fixed step chosen by the game; rendering runs once per presented frame.

## Building a game on nn3d

In your game's `CMakeLists.txt`, add nn3d with `FetchContent` and link your executable to `nn3d_main` and `nn3d`.

```cmake
include(FetchContent)
FetchContent_Declare(nn3d GIT_REPOSITORY https://github.com/StealthDobie/2NN3D.git GIT_TAG main)
FetchContent_MakeAvailable(nn3d)

add_executable(mygame game.c)
target_link_libraries(mygame PRIVATE nn3d_main nn3d)
```

When you include nn3d as a dependency, `NN3D_BUILD_EXAMPLES`, `NN3D_BUILD_TESTS`, and `NN3D_WERROR` default to `OFF`. Use `NN3D_SCENE_MAX_NODES` and `NN3D_PHYSICS_MAX_BODIES` to set the scene and physics capacities.

`nn3d_main` provides the entry point and calls `game_frame` once per frame on desktop and web. Define your game state and implement the four callbacks declared in [game.h](include/nn3d/game.h).

```c
#include "nn3d/game.h"

struct game { input_t input; /* window, scene, renderer, ... */ };

game_status_t game_create(game_t **out_game, int argc, char **argv); /* build everything */
input_t *game_input(game_t *game);          /* where the engine puts key and mouse events */
game_status_t game_frame(game_t *game);     /* one frame: step, draw, swap */
void game_destroy(game_t *game);            /* release everything */
```

Set input bindings with `input_map_t`, controller speeds with `control_cfg_t`, the camera lens and chase arm with `camera_cfg_t`, and the fixed step with `timestep_cfg_t`. To load assets beside the executable, use `host_base_path()` and `path_join`. For a camera and lighting setup, see [demo.c](examples/rover/demo.c).

## Recording and replaying input

Use [replay.h](include/nn3d/replay.h) to record the input consumed by fixed simulation steps. Call
`replay_init` with caller-owned step storage, the fixed step in seconds, and the number of action
IDs. The recording and playback games must agree on the action order and initial scene.

- On each input frame, call `replay_latch` before `input_end_frame`. Presses survive frames with
  zero steps. The first successful `replay_record` consumes them once.
- At each fixed step, pass `replay_record` the device input and the absolute yaw and pitch the
  simulation uses, in radians. With the built-in controller, `control_look_capture` copies the
  angles it applies into a caller-owned vector and leaves it alone on frames without look input.
  Initialize the vector to the authored angles and keep it across frames. Reconstructing angles
  from the quaternion can change their bits. The replay stores pitch (X) and yaw (Y). Games
  that also vary roll must reproduce it separately.
- For playback, call `replay_apply` with the tick index and a simulation `input_t`. Apply its
  returned angles using the same pose setters as the live game, update the scene, then latch the
  scripted actions and drive physics. Skip frame-driven mouse look during playback. A recording
  game can use a separate simulation input to run the freshly recorded tick through this same path.
- `replay_save` and `replay_load` use a versioned file. Headers with a different step length or
  action count are rejected.
- `replay_hash` covers every live node, including a frame-driven chase camera. In a mixed scene,
  use `replay_hash_nodes` with references to the nodes whose local transforms affect gameplay.
  Include their gameplay ancestors. All live bodies still contribute pose, velocity, and ground
  flags. Passing `NULL, 0` hashes just those body fields.

The [headless replay test](tests/README.md#fixed-step-replay) shows a complete playback loop.

## Measuring frame time

A game can keep a caller-owned `perf_t` from [perf.h](include/nn3d/perf.h). Pick the history length
and hitch multiplier with `perf_init`. Use `host_ticks_ns()` at each boundary, or supply synthetic
timestamps in tests.

1. Call `perf_frame_begin` at the start of the frame. Pair `perf_scope_begin` and `perf_scope_end`
   around simulation, rendering and presentation. Repeated simulation intervals accumulate.
   Include `window_swap` inside `PERF_PRESENT` so vsync wait is measured separately. If the host
   paces callbacks, measure from the previous presentation and include the gap before the next
   callback in a second present interval. This keeps FPS tied to the actual frame cadence.
2. After `render_draw`, copy `renderer.stats`. It counts submitted draws, triangles, program binds
   and texture binds for that call, including shadow and fullscreen passes. HUD draws are separate.
   Set `pass.measure_gpu` to request timing. The renderer polls one outstanding query on a later
   timed draw and skips sampling while it is pending. Until a valid result arrives, GPU time is
   unavailable. WebGL also discards results after a disjoint event.
3. Commit the frame with `perf_frame_end`, passing the actual fixed-step count and draw statistics.
   On the next frame, call `perf_summarize` and `perf_build_overlay` with a reusable `hud_batch_t`.
   Draw a background with `render_draw_hud_rect`, then submit the text with `render_draw_hud_batch`.

The overlay reports frame time in milliseconds, FPS from the mean, fixed steps, CPU time excluding
present, the most recent GPU time, draw calls and triangles. The [GPU harness](tests/gpu/profile.c)
shows a working client. Measurements never feed back into the fixed-step simulation.

## Web build

The same sources build for the browser with Emscripten (`brew install emscripten` on macOS).

```
emcmake cmake -S . -B build-web -DCMAKE_BUILD_TYPE=Release
cmake --build build-web
ctest --test-dir build-web --output-on-failure
python3 -m http.server 8765 --bind 127.0.0.1 --directory build-web/examples/rover
```

Then open `http://localhost:8765/rover.html`. A browser will not load the page from a `file://` path, so it has to be served. `ctest` runs the core tests under Node.

The build uses Emscripten's SDL3 port (`--use-port=sdl3`), requests WebGL 2, and packs the rover's assets into `rover.data`.

What differs in a browser:

- Click the canvas in a normal browser tab to capture the mouse. Moving it turns the view while the pointer is locked. Esc releases capture.
- Quitting stops the game and leaves the last frame on the page. Reload to play again.
- `--self-test` is a native check; the page does not run it.

## Assets

`examples/rover/assets` holds generated OBJ meshes and BMP textures. They are checked in so a build needs no Python. To change them, edit `examples/rover/tools/gen_assets.py` and rerun it; its output is deterministic. The engine's built-in shader programs are compiled into the library. A game can add its own with `shader_build` or `shader_build_files`.

## Contributing

Start with the [open issues](https://github.com/StealthDobie/2NN3D/issues). The [contribution guide](CONTRIBUTING.md) explains how to test a change and submit it for review.

[AGENTS.md](AGENTS.md) describes the project's C style and module boundaries.

## References

- [Learn C Games Programming](https://learncgames.com/) by David Bolton: a reference for game programming in C with SDL.
- [write-legible-c](https://github.com/7etsuo/write-legible-c): the project's C style guide.
- [SDL3](https://wiki.libsdl.org/SDL3/FrontPage): window, input, timing, and the main-callback entry point.
- [stb_image](https://github.com/nothings/stb): image decoding. Its [licence notices](third_party/stb_image.h) offer a choice of MIT or public domain.

## Licence

nn3d is licensed under the [MIT License](LICENSE). Vendored third-party code retains its own licence notices.
