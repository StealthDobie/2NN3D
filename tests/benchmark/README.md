# WebGL 2 instance comparison

Run from this directory. Use an active Emscripten SDK, a host C compiler, Git, tar, Node
and Python with Playwright and Pillow. The reference run used Emscripten 7.0.5, Node 24,
Playwright 1.62.0 and Pillow 12.2.0. The regular engine build has no new dependencies.

```sh
npm ci --ignore-scripts --no-audit --no-fund
npm test
npm run build -- 12459fdab2e93e73c3634f4d8b8dc4887d4b7b54
python3 -B run.py --channel chrome --angle metal --groups 80 --warmup 144
python3 -B report.py results
```

The optional build argument is a trusted, locally available Git revision with the
compatible instance pass. It builds that revision's streaming control from an archive
of the required sources. Without the argument, the control uses the current streaming
code, including any improvements shared with resident rendering. Check the baseline SHA
and bundle hashes in `build/manifest.json`. The runner verifies these hashes before use.

Omit `--angle metal` on other platforms. Omit `--channel chrome` to use Playwright's Chromium
after `python3 -m playwright install chromium`. Check the reported GPU before comparing
machines. The runner serves only `build/` on an ephemeral loopback port. Use a new
`--out` directory per experiment. The interactive `report.html` is standalone. Keep the
`results.json` and PNGs to audit the run. An example quick check follows.

```sh
python3 -B run.py --scenes forest flight --repeats 1 --groups 6 --pacing 0 --out results/smoke
```

## What runs

- Forest renders 100,000 pines plus the river and banks.
- City moves 256 light sources. Each shades its own tower's window strips on the CPU.
- Physics samples 1,000 independent ballistic trajectories with elastic ground bounces.
- Flight advances at 120 m/s and refills a ring of terrain rows. Updated spans are
  available to all three adapters.
- Arena animates 64 articulated figures using synthetic 10 Hz movement updates.

The scene generators, per-frame updates, camera, 32-byte instance layout, index arrays
and draw order are shared. The browser uses a single-sample RGBA canvas with depth,
an opaque white albedo and no display transform. All geometry is submitted. Each
2NN3D batch has one enclosing cell. The optimized JS adapters use explicit instance
counts and fixed batch membership. Three.js uses InstancedBufferGeometry with
RawShaderMaterial. Babylon.js uses interleaved instance buffers with ShaderMaterial.
Both call their scene renderer and receive the production opaque shader directly from
`src/gfx/glsl_instances.c`. The C adapter invokes mesh and texture upload, validation and
the production `render_instances_draw` pass in WebAssembly. This deliberately bypasses
the rest of `render_draw`, including its scene queue and display passes. The control
retains the shader of the selected engine revision.

The benchmark isolates instance rendering. It cannot rank complete games, the engines'
physics solvers, live network latency, per-pixel light selection, post-processing, or
mobile performance. JavaScript and WebAssembly code sizes cover only what these adapters
link. Results include local startup, JS heap and backing storage after collection, and
Wasm linear-memory capacity separately. No counter measures total process or GPU memory.

## Reading the numbers

Runs rotate the order of four fresh contexts in one browser. Use multiples of four
repeats and keep the machine otherwise idle. The default target is 1280 × 720.
Each timed group starts after draining the previous group. CPU submission samples
the first draw after its scene update. Wall time includes the full group and a blocking
one-pixel read, divided by frames per group. Disjoint GPU timer queries span the group,
so they may include idle time. Invalid or unavailable queries are omitted. Timing
components overlap. Browser animation intervals and synthetic key-to-readback samples
are measured separately. Neither a drained group nor a callback measures scanout.

After timing, the runner instruments indexed draw and buffer upload calls. It rejects
incorrect triangle totals, GL errors, blank or frozen frames, changed replay images and
any RGB mismatch against the control at frames 0, 1, 61, 137 and 240. Frame 1 exercises
a partial terrain update. The report pools the samples per scene, shows medians and
p95s, and uses a 5% tie band for comparisons with the fastest rival in each scene.
The band is a practical cutoff. Repeat runs are necessary for small differences.
