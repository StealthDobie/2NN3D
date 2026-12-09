The example game. `game.c` defines the four `nn3d/game.h` functions, `rover.c` owns the window, engine objects, and fixed-step frame, `demo.c` holds everything specific to this game as data (bindings, tuning, props, colours, asset names), and `selftest.c` is the scripted check behind `--self-test`. The build copies `assets/` beside the executable.

The game loads `assets/course.txt` at startup. Records can appear in any order. Blank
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

Launch `rover --grayscale` to apply the example's luminance shader to the world before
drawing the HUD. Use `rover.html?grayscale=1` for the same effect in a browser.
The native flags can be combined in either order, for example
`rover --self-test frame.ppm --grayscale`. With no flag the rover draws directly to the window.
