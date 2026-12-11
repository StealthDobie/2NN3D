# nn3d

A small 3D game engine in C11, with a driveable example game.

nn3d has an in-tree math library, scene graph, rigid-body physics on a heightfield, a chase and free-fly camera, an action-mapped input layer, and an OpenGL renderer with a skybox. SDL3 provides the window and input. The engine is a set of libraries; `examples/rover` is a game built on top of them in the same way a game in another repository would be.

## Status

| Platform | State |
| --- | --- |
| macOS (Apple silicon, Homebrew SDL3) | Builds, tests pass, rover runs |
| Linux | Core and windowed rover pass CTest with GCC, SDL3, Mesa software GL and an Xvfb display |
| Web (Emscripten 7.0.2, WebGL 2) | Builds, core tests pass under Node, rover renders and responds to keyboard and pointer-locked mouse input in desktop Chrome |

The renderer uses only the calls shared by OpenGL 3.3 core and OpenGL ES 3.0, and shaders are written once and given a version line at load, so the desktop and web builds share all engine code.

## Requirements

- CMake 3.16 or newer and a C11 compiler
- SDL3 (`brew install sdl3` on macOS, `libsdl3-dev` or a source build on Linux)
- Python 3, only to regenerate the example's assets

stb_image is vendored in `third_party/`.

## Build, run, test

```
cmake -S . -B build
cmake --build build
./build/examples/rover/rover
ctest --test-dir build --output-on-failure
```

The native test suite checks the engine and the rover. Its audio test plays a WAV twice using SDL’s dummy output. `nn3d_core_test` is headless: it links only the SDL-free, GL-free core. `rover_self_test` opens a window, scripts the rover, and checks motion, the chase camera, and the pixels of a drawn frame; it carries the `gpu` label, so `ctest -LE gpu` skips it on a machine with no display. `rover --self-test frame.ppm` also saves the frame it checked.

`cmake -DNN3D_HEADLESS=ON` builds just the core and its tests and needs neither SDL nor OpenGL.

CI uses one workflow file, `.github/workflows/ci.yml`. Its Linux job tests the headless configuration, then runs the full Release build under Xvfb with Mesa software rendering. The windowed suite includes an [engine renderer harness](tests/README.md) that compares a fixed scene against its llvmpipe reference.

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
| `examples/rover/` | The example game, its assets, and its asset generator |
| `third_party/` | stb_image |

Three libraries come out of the build:

- `nn3d_core`: everything in `src/core`. Links only libm and stb_image.
- `nn3d`: the core plus the window and renderer.
- `nn3d_main`: the process entry point. It calls four functions the game defines.

Conventions: right-handed, Y up, local forward is -Z, positive yaw is counter-clockwise seen from above. Simulation runs on a fixed step chosen by the game; rendering runs once per presented frame.

## Building a game on nn3d

A game is its own CMake project. Nothing in the engine names the rover, so the steps are the same in another repository:

```cmake
include(FetchContent)
FetchContent_Declare(nn3d GIT_REPOSITORY https://github.com/StealthDobie/2NN3D.git GIT_TAG main)
FetchContent_MakeAvailable(nn3d)

add_executable(mygame game.c)
target_link_libraries(mygame PRIVATE nn3d_main nn3d)
```

Pulled in this way, the engine builds only its libraries: examples, tests, and `-Werror` are on by default only when nn3d is the top-level project (`NN3D_BUILD_EXAMPLES`, `NN3D_BUILD_TESTS`, `NN3D_WERROR`). Scene and physics capacities are set with `NN3D_SCENE_MAX_NODES` and `NN3D_PHYSICS_MAX_BODIES`.

The game does not write `main` or a loop. It defines the four functions declared in `nn3d/game.h`, and the engine calls them:

```c
#include "nn3d/game.h"

struct game { input_t input; /* window, scene, renderer, ... */ };

game_status_t game_create(game_t **out_game, int argc, char **argv); /* build everything */
input_t *game_input(game_t *game);          /* where the engine puts key and mouse events */
game_status_t game_frame(game_t *game);     /* one frame: step, draw, swap */
void game_destroy(game_t *game);            /* release everything */
```

One frame at a time is the shape a browser requires, so the same game code runs natively and on the web.

Everything a game tunes is passed in rather than compiled into the engine: key and mouse bindings (`input_map_t`), controller speeds (`control_cfg_t`), lens and chase arm (`camera_cfg_t`), fixed step (`timestep_cfg_t`), terrain size, sky, light and colours (`render_pass_t`), and the asset directory (`host_base_path()` plus `path_join`). `examples/rover/demo.c` shows each of them in use and is the place to start reading.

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

The same sources build for the browser with Emscripten (`brew install emscripten` on macOS). Built and run with Emscripten 7.0.2.

```
emcmake cmake -S . -B build-web -DCMAKE_BUILD_TYPE=Release
cmake --build build-web
ctest --test-dir build-web --output-on-failure
python3 -m http.server 8765 --bind 127.0.0.1 --directory build-web/examples/rover
```

Then open `http://localhost:8765/rover.html`. A browser will not load the page from a `file://` path, so it has to be served. `ctest` runs the core tests under Node.

The build uses Emscripten's SDL3 port (`--use-port=sdl3`), requests WebGL 2, and packs the rover's assets into `rover.data`. The page is Emscripten's default shell.

What differs in a browser:

- Click the canvas in a normal browser tab to capture the mouse. Moving it turns the view while the pointer is locked. Esc releases capture. Verified with desktop Chrome 158 on macOS.
- Quitting stops the game and leaves the last frame on the page. Reload to play again.
- `--self-test` is a native check; the page does not run it.

## Assets

`examples/rover/assets` holds generated OBJ meshes and BMP textures. They are checked in so a build needs no Python. To change them, edit `examples/rover/tools/gen_assets.py` and rerun it; its output is deterministic. The engine's three shader programs are compiled into the library. A game can add its own with `shader_build` or `shader_build_files`.

## Workflow

All work goes through GitHub. Planned work is a [GitHub issue](https://github.com/StealthDobie/2NN3D/issues), and the roadmap lives there. A change lands as a pull request that names the issue it addresses, and the Actions workflow runs the tests on it.

## Code style and agent guidance

The C in this repository follows the [write-legible-c](https://github.com/7etsuo/write-legible-c) standard, and the tree was reviewed with that tool: one status enum per module, a contract comment on every function, named constants, bounded loops, small functions. `AGENTS.md` records the build commands, the module boundaries and the reason for each, and what counts as done, for people and coding agents alike.

## References

- [Learn C Games Programming](https://learncgames.com/) by David Bolton: tutorials and ebooks on writing games in C with SDL. It was the reference for the C and SDL fundamentals here. Its material is 2D; the 3D math, physics, and rendering in nn3d are not taken from it.
- [write-legible-c](https://github.com/7etsuo/write-legible-c): the C standard and review skill used on this code.
- [SDL3](https://wiki.libsdl.org/SDL3/FrontPage): window, input, timing, and the main-callback entry point.
- [stb_image](https://github.com/nothings/stb): image decoding, public domain.

## Licence

nn3d is licensed under the [MIT License](LICENSE). Vendored third-party code retains its own licence notices.
