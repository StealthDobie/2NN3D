# nn3d

A small 3D game engine in C11, with a driveable example game.

nn3d has an in-tree math library, scene graph, rigid-body physics on a heightfield, a chase and free-fly camera, an action-mapped input layer, and an OpenGL renderer with a skybox. SDL3 provides the window and input. The engine is a set of libraries; `examples/rover` is a game built on top of them in the same way a game in another repository would be.

## Status

| Platform | State |
| --- | --- |
| macOS (Apple silicon, Homebrew SDL3) | Builds, tests pass, rover runs |
| Linux | Headless core builds and its tests pass (GCC, x86-64 and arm64). Window and renderer written, not yet built |
| Web (Emscripten 7.0.2, WebGL 2) | Builds, core tests pass under Node, rover runs in a browser. Mouse capture not yet verified |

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

`ctest` runs two tests. `nn3d_core_test` is headless: it links only the SDL-free, GL-free core. `rover_self_test` opens a window, scripts the rover, and checks motion, the chase camera, and the pixels of a drawn frame; it carries the `gpu` label, so `ctest -LE gpu` skips it on a machine with no display. `rover --self-test frame.ppm` also saves the frame it checked.

`cmake -DNN3D_HEADLESS=ON` builds just the core and its tests and needs neither SDL nor OpenGL.

CI is one GitHub workflow, `.github/workflows/ci.yml`, that makes the headless build on Linux and runs the core tests. The rover self-test needs a display, so it runs locally.

## Rover controls

| Input | Action |
| --- | --- |
| W A S D or arrows | Drive, or fly in free camera |
| Mouse | Look |
| Space | Jump, or rise in free camera |
| Left Ctrl | Descend in free camera |
| C | Switch between chase camera and free flight |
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
| `tests/` | Headless tests of the core |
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

- Click the canvas to capture the mouse; a browser only allows that after a click, and Esc releases it. Mouse look depends on that capture, which has not been tested, so treat it as unverified.
- Quitting stops the game and leaves the last frame on the page. Reload to play again.
- `--self-test` is a native check; the page does not run it.

## Assets

`examples/rover/assets` holds generated OBJ meshes and BMP textures. They are checked in so a build needs no Python. To change them, edit `examples/rover/tools/gen_assets.py` and rerun it; its output is deterministic. The engine's three shader programs are compiled into the library. A game can add its own with `shader_build` or `shader_build_files`.

## Roadmap

Not implemented yet, roughly in dependency order:

1. Node and body removal, with resource handles that outlive a single scene. Everything below that loads or unloads content needs this first.
2. Quaternion node rotation. Nodes store pitch, yaw, and roll today, which is fine for a level-horizon camera but cannot represent tumbling bodies or a free-roll camera, and it makes yaw look like roll when the free camera points steeply up or down. Store orientation as a quaternion in the scene node and keep the Euler setters as a convenience.
3. Data-driven scenes: load levels, props, and bindings from files instead of C tables.
4. Scene graph culling: bounding volumes per node and frustum tests before draw.
5. Materials and shader effects: per-node material data, fog, shadows, post-processing passes.
6. Particle systems.
7. HUD and menu UI: text and 2D quads in screen space.
8. Audio through SDL3 audio streams.
9. Smaller items: render interpolation between fixed steps, camera boom collision, OBJ files without normals or texture coordinates.

## Code style and agent guidance

The C in this repository follows the [write-legible-c](https://github.com/7etsuo/write-legible-c) standard, and the tree was reviewed with that tool: one status enum per module, a contract comment on every function, named constants, bounded loops, small functions. `AGENTS.md` records the build commands, the module boundaries and the reason for each, and what counts as done, for people and coding agents alike.

## References

- [Learn C Games Programming](https://learncgames.com/) by David Bolton: tutorials and ebooks on writing games in C with SDL. It was the reference for the C and SDL fundamentals here. Its material is 2D; the 3D math, physics, and rendering in nn3d are not taken from it.
- [write-legible-c](https://github.com/7etsuo/write-legible-c): the C standard and review skill used on this code.
- [SDL3](https://wiki.libsdl.org/SDL3/FrontPage): window, input, timing, and the main-callback entry point.
- [stb_image](https://github.com/nothings/stb): image decoding, public domain.

## Licence

No licence file has been added yet, so the code is not currently licensed for reuse.
