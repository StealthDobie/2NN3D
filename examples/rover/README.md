# Rover

Drive across the terrain with WASD or the arrow keys, look with the mouse, and press Space to jump. Press C to switch between the chase and free-fly cameras.

[game.c](game.c) implements the nn3d callbacks. [rover.c](rover.c) manages the window and advances the simulation at a fixed timestep. [demo.c](demo.c) sets up the scene, camera, and lighting. [selftest.c](selftest.c) runs the scripted driving checks for `--self-test`.

## Course and controls

The build copies `assets/` beside the executable. At startup, the rover loads [course.txt](assets/course.txt). Records can appear in any order. Blank
lines and `#` comments are allowed. The loader reports the file and physical line on error.

| Record | Fields |
| --- | --- |
| `player` | X, Z in metres, then rotation quaternion X Y Z W |
| `rock`, `crate`, `push-crate` | X, Z, positive scale, dynamic flag (0 or 1), then quaternion |
| `axis` | Action followed by `keys POSITIVE NEGATIVE`, `mouse-x` or `mouse-y` |
| `edge` | Action and physical key name, for example `edge jump space` |

A course needs one player, at least one prop, one axis and one edge. Quaternions are
normalized. Box props can turn in quarter turns that keep their faces axis-aligned.
The optional `push-crate` designates one dynamic crate for the scripted push test.
Use lowercase key names from `nn3d/input.h`, dropping the `INPUT_KEY_` prefix.
See the shipped course for all action names. Edit `tools/gen_assets.py` and regenerate
the checked-in asset to change the default course.

## Grayscale rendering

Run `rover --grayscale` to render the world in grayscale before drawing the HUD. Use `rover.html?grayscale=1` for the same effect in a browser.
The native flags can be combined in either order, for example
`rover --self-test frame.ppm --grayscale`. With no flag the rover draws directly to the window.
