`gen_assets.py` writes the crate, the rover, the heightfield, the terrain colour, and the sky faces into `../assets`. Output is deterministic. The height image is 65 pixels square with byte 255 meaning 6 metres, matching `DEMO_TERRAIN_CELL_M` and `DEMO_HEIGHT_SCALE_M` in `demo.c`.

## Frame budget benchmark

Use a Release build. The runner measures the same deterministic camera route on desktop and
in Chrome. It records 120 callback intervals after 12 warmup frames. Save the JSON output from
both the full and lean presets. A browser run needs the Python Playwright package and Google
Chrome. Keep the game tab visible throughout the run.

```sh
python3 examples/rover/tools/benchmark_lod.py --native build/examples/rover/rover --preset full
python3 examples/rover/tools/benchmark_lod.py --browser build-web/examples/rover/rover.html --preset lean
```

Each report identifies the renderer, drawable resolution, presentation pacing and artifact
hashes. Browser reports hash the packaged build and any successful same-origin fetch under
`assets/`. Files present beside the build but never fetched do not affect browser evidence.
The report includes the median, p95, p99 and worst interval, aggregate draw calls and triangles,
and the number of frames over each budget. The 120 FPS budget is 8.33 ms. The 60 FPS budget
is 16.67 ms. These are callback intervals including presentation waits. Display refresh and
browser timer precision can move results slightly above a budget. Native swap-interval fallback
caps the run at 60 FPS. Compare matching presets, resolutions, devices and pacing modes.
