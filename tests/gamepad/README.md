# Gamepad check

This client uses the engine's normal platform callbacks. It drives a free node and shows
its position and rotation alongside the input. No example assets or bindings are needed.

## Desktop

From the repository root on a native SDL3 and OpenGL build host, run

```sh
cmake -S tests/gamepad -B pad-build -DCMAKE_BUILD_TYPE=Release
cmake --build pad-build --parallel
ctest --test-dir pad-build --output-on-failure
./pad-build/gamepad
```

The window smoke test draws two frames. Use `-LE gpu` without a display or configure with
`-DNN3D_HEADLESS=ON` to build only the device-free check. It feeds a turn while driving,
checks that holding South does not repeat, clears a pending press and both sticks, then
feeds fresh input through the same `pad_frame` used in the window.

## Chrome

With Emscripten and Node on the path, run

```sh
emcmake cmake -S tests/gamepad -B pad-web -DCMAKE_BUILD_TYPE=Release
cmake --build pad-web --parallel
ctest --test-dir pad-web --output-on-failure
python3 -m http.server 8000 --bind 127.0.0.1 --directory pad-web
```

Open [the check](http://127.0.0.1:8000/gamepad.html) in Chrome, focus the canvas and
press a pad button to expose the device. The web CTest uses Node and no device.

## Record on both platforms

Use one controller. Save the terminal or browser console output and note the build,
platform, controller and connection. Enter logs a frame. Moving into or out of the dead
zone, pressing or releasing South and requesting rumble also log samples.

1. Push the left stick forward and the right stick right. Press Enter. Check nonzero
   `dt`, changing XYZ in metres and decreasing yaw in radians. Right stick up increases
   pitch. Each frame uses `control_look_frame` with elapsed seconds capped at 0.1.
2. Hold both sticks and South. Check that the total increases once, then unplug while
   holding. Press Enter twice. Movement, look, held and pressed must all read zero.
   Position, yaw, pitch and count must stay fixed. Centred sticks and an absent controller
   both read zero. Use the platform to confirm which device is connected.
3. Release the controls and reconnect. In Chrome refocus and tap a button if needed.
   Repeat drive and look, then press South once. Check that the count increases by one.
4. West or R requests a 250 ms pulse at half scale. East or 0 submits zero scale.
   Record the last result and whether any vibration was felt. A submitted request can
   still be denied by the browser. Try R with the pad disconnected for an unavailable
   result. Escape exits.
