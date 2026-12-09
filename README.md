# nn3d

A small OpenGL 3.2 game engine in C, with a driveable demo.

Build and run:

```
cmake -S . -B build
cmake --build build
./build/nn3d
```

`./build/nn3d --self-test` scripts the rover, checks the chase camera, and writes `/tmp/nn3d-frame.ppm`. `ctest --test-dir build` runs the window-free checks.

WASD moves the rover. The mouse looks. Space jumps. C switches between the chase camera and free flight. F1 draws colliders. R resets. Esc quits.

The world is Y-up and right-handed. The rover's nose is local -Z.
