The example game. `game.c` defines the four `nn3d/game.h` functions, `rover.c` owns the window, engine objects, and fixed-step frame, `demo.c` holds everything specific to this game as data (bindings, tuning, props, colours, asset names), and `selftest.c` is the scripted check behind `--self-test`. The build copies `assets/` beside the executable.

The game loads `assets/course.txt` at startup. The first line holds the player's X and Z in
metres followed by a local rotation quaternion (X, Y, Z, W). A `rock` or `crate` line holds X, Z, scale, a dynamic flag (0 or 1) and the same quaternion. Prop colliders remain axis-aligned. The scripted
self-test expects the last prop to be the pushable crate. An `axis` line holds action, source,
positive key and negative key. An `edge` line holds action and key. Action numbers are in
`demo.h`. Source and USB HID key numbers are in `nn3d/input.h`. Edit the generator to change
the checked-in course.
