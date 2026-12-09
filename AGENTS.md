# nn3d

C11 OpenGL 3.2 core engine. SDL2 is the platform. stb_image decodes files. Math, scene, and physics are in-tree.

## Commands

```
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
./build/nn3d
./build/nn3d --self-test
python3 tools/gen_assets.py
```

The build uses `-Wall -Wextra -Werror -Wconversion -Wshadow`. stb_image is the one target compiled with warnings disabled.

## Frame

Right-handed, Y up. Local forward is -Z. Positive yaw is counter-clockwise from above. `forward (0,0,-1) × up (0,1,0) = right (1,0,0)`. The chase boom `(0, height, distance)` sits behind the follow node. Mouse right decreases yaw.

## Scene and time

A parent index is lower than its child, so `scene_update` is one forward pass. Physics bodies are roots. The terrain node stays at the origin with scale 1. Simulation steps at 60 Hz. The window presents on vsync. At most 5 steps run per frame. Frame dt is clamped to 0.25 s.

## Boundaries

SDL stays in the window and input modules. OpenGL stays in mesh, texture, shader, skybox, and render.

## Play

WASD moves. The mouse looks. Space jumps. C toggles chase and free fly. F1 draws colliders. R resets. Esc quits.

```c
vec3_t wish = control_wish_dir(forward, forward_axis, strafe);
/* +forward follows planar -Z at yaw 0. +strafe follows +X. */
```
