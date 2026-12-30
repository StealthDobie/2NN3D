# Orbit Rush · Copper Wash

The default local renderer benchmark uses the Steel Cybertruck (vehicle 28), a section of the
original Free Roam terrain and the game's 120 Hz driving model. The inputs come
from a **trusted local Orbit Rush checkout**. The extractor executes game code in
Node. Its VM context isolates global names and offers no security boundary.

The browser comparison uses the same opaque geometry, camera, lighting and
shader in 2NN3D, Three.js and Babylon.js. The streaming control keeps the
reference revision's shader and original draw layout for pixel checks.

## Prepare the local drive

From `tests/benchmark`, install the pinned dependencies as described in
[the benchmark guide](README.md). The reference input revision is
`4b9b22049640d13b4753a8b34452debb8e8666ce`. Set `ORBIT_DIR` to the root of that
checkout. Keep the generated pack, game sources and output images local.

```sh
mkdir -p build
node orbit.mjs "$ORBIT_DIR" build/orbit.bin
```

The extractor refuses to overwrite the pack. Each generation prints the route
length in frames, triangle counts and file digest. The pack contains up to
56 indexed meshes, display tints, finish parameters and 640 pose and camera samples.
A precomputed drive removes simulation variance from the comparison. The route
covers about 296 m from Copper Wash towards Sunstone Arch. It includes the truck's
wheel and body detail, roof rack, traction boards, trail, rocks and saguaros.

This is a slice of the game. It uses a limited opaque palette, a common steel
finish to avoid per-triangle gradients, sampled terrain and rigid yaw-only vehicle
poses. Wheels retain their geometry and fixed pivots. Wheel spin, body pitch and
roll, translucent foliage cards, text, dust, UI, sky textures, live reflections
and the full game material pipeline are outside the test.

## Compare renderer submissions

Use a fresh output directory. The program checks that the pack still matches
the build manifest. Omit the Metal override on other platforms.

```sh
node build.mjs --orbit
python3 -B run.py --channel chrome --angle metal --out results/copper
python3 -B replay.py results/copper/results.json
python3 -B report.py results/copper
python3 -B strict.py results/copper/results.json
```

Streaming builds submit the original parts in all four adapters. In resident
builds the three contenders group adjacent meshes with a common pose. For the
reference pack this gives one moving draw for 22 truck parts and one fixed draw
for 27 terrain parts. Per-vertex RGB preserves the source colours. Each frame
updates a single 32-byte pose. The unmodified streaming control still submits
49 draws. Both configurations retain the full 184,023 triangles in source order.
Build with `--separate` to compare the original 49 draws in all four adapters.
Keep grouped and separate results in different campaigns.

## Compare textured terrain

Build with `--orbit --textured` for a separate comparison. This adds a 512×512 sRGB grit tile, projected UVs, repeat wrapping and trilinear
filtering to the stationary scenery. The truck samples a white texture and keeps
its vertex colours. The three contenders use the same production textured
instance shader. Geometry, camera, lighting, fog, pose updates and grouping
stay fixed. This pass still excludes the full renderer's shadows, reflections,
material response and final display transform.

```sh
node build.mjs --orbit --textured
for run in grit-a grit-b; do
  python3 -B run.py --channel chrome --angle metal --pacing 640 --out "results/$run"
  python3 -B replay.py "results/$run/results.json"
  python3 -B report.py "results/$run"
done
python3 -B strict.py --lead results/grit-a/results.json results/grit-b/results.json
```

The build compiles the tile generator with a host C compiler and records a
digest for the raw pixels. Before scoring, an untimed audit checks both bound
albedos, their sRGB encoding and level-zero bytes, the sampler settings,
an opaque nonblack texel at each of the nine smaller mip levels, and the first
terrain batch's uploaded UVs. The 640 paced frames cover one whole
route per round. The default 64 cover its first tenth. Keep textured and
white campaigns separate. Rebuild without `--textured` to run `--controls`.

## Route coverage

Use `--controls` in a separate output directory for the five synthetic scenes.
The timed sequence covers
all 640 positions. A separate paced sequence starts again at zero. The pixel
replay verifies both sequences in order, including the transition. The strict
verdict applies only to this route on this device.
