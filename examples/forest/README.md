# Northfall • Station 07

Walk down the road past KITE 07. Cross the yellow stripe between the two posts, then
return to the station. The desktop window title tracks the survey.

Use W A S D to walk, the mouse to look, left Shift to run, R to restart and Escape to quit.
Movement stays in the road corridor. KITE patrols independently. A gold progress bar
tracks the descent and turns teal for the return. The percentage above it tracks each
leg separately. COMPLETE confirms a successful round trip. The small wheeled scout and hovering
robot are decorative. The fictional first-person prop has no interaction or combat controls.

## Build

Install the engine's normal build dependencies plus Python 3.10 or later with NumPy and Pillow.
From the repository root on Linux or macOS run

    python3 -m pip install numpy pillow
    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DNN3D_BUILD_FOREST=ON
    cmake --build build --target forest
    ./build/examples/forest/forest
    ctest --test-dir build -R 'forest_(walk|route)' --output-on-failure

For WebGL 2 use the same option with emcmake, build the forest target, and serve the
resulting examples/forest directory over HTTP. Open forest.html and click the canvas.
The build expands the scene locally. Allow about 120 MB for the web data file.

Run with `--self-test station.ppm` for a settled opening frame. Append `reverse`, `valley`,
`team`, `service`, `close` or `walk` to change the camera. The walk check feeds forward motion
and horizontal look at a fixed frame interval and checks movement, GL status and image
readback. Use `route` to run to the survey line and back under a frame limit.

## Rendering

A directional depth map supplies filtered surface shadows and 24 visibility samples per
camera ray for mist. Eight subpixel projection offsets feed temporal antialiasing with
camera reprojection, depth rejection and local colour bounds. Moving objects have no
velocity buffer, so KITE may leave short trails. The survey display is drawn after the
temporal resolve. A second density integration places patchy fog in the valley.

The station captures six views of the environment into a single texture at startup.
Windows and puddles sample this static probe and the [sky panorama](assets/sky/README.md).
For nearby puddles, a screen-space depth search also samples visible objects. It can
miss thin geometry or surfaces outside the view. The station probe supplies the fallback.
The panes use a projected blind and warm light behind the glass. A depth-based contact
pass estimates nearby occlusion. The scene build also samples 32 directions around
KITE's rest pose to darken recessed surfaces. Wind moves needle and grass tips in both
the colour and shadow passes. Nearby trees use tapered trunks and crossed needle
sprays along the generator's branch axes. Distant trees use a projected crown texture.
KITE's legs use height-weighted vertex displacement.
The public build includes a decorative prop only. A local artwork directory with
`hands.npz` and `hands.jpg` can be selected with `-DNN3D_FOREST_VIEW=/absolute/path`
when configuring a fresh build.

See [environment and KITE](assets/README.md), [surface scans](assets/materials/README.md),
[decorative robots](droids/README.md) and [foreground art](view/README.md).
