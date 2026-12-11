# Engine tests

`nn3d_core_test` links only the core library. Its module suites write small fixtures into the directory passed on the command line. Use `-DNN3D_HEADLESS=ON` to build without SDL or OpenGL, or use `ctest -LE gpu` to skip window tests in a full build.

`nn3d_gpu_test` is a public `game.h` client with its own camera, ridge, block and texture. It checks shadows, fog and post-processing individually against an all-off frame, samples lit and shadowed ground, checks the grayscale output, and requires byte-identical readback after bypass. It draws at 320 × 180 and 160 × 90 to exercise post-target resizing. The rover keeps its own motion, camera, HUD and scene checks.

The profiler tests feed synthetic timestamps into the core recorder. The GPU harness also draws
four measured frames so the driver can return timing results on later frames. It checks the
submission counts for the two meshes, the shadow and fullscreen passes, and reads back both panel
and text pixels. GPU time may read `n/a` until a result is available, or for the whole run when
the driver withholds the timer. The reference image is captured before the overlay is drawn.

![Performance overlay on the GPU test scene in Chrome](performance-overlay.png)

## Run without the examples

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DNN3D_BUILD_EXAMPLES=OFF
cmake --build build --parallel
ctest --test-dir build -R nn3d_gpu_test -V
```

The harness finds its bundled inputs beside the executable, so you can run it from any directory. CTest runs it from the build root. On Linux without a display, use the Xvfb environment below. CI requests Mesa llvmpipe and logs the actual renderer and golden verdict. A native run with `GALLIUM_DRIVER=llvmpipe` fails if GL reports another renderer. Other desktop drivers normally report the difference as advisory. Pass `--strict` to enforce the same limits there.

## Review or regenerate the golden

The reference is one opaque, top-down 320 × 180 PPM of the shadowed scene with ground fog. The comparison includes alpha (implicitly 255 in the reference). A maximum channel difference above 8 fails. More than 24 pixels with any channel difference above 1 also fails. The harness writes `llvmpipe-diff.ppm` in the working directory on a failed comparison. Black means unchanged. Each differing channel is amplified 16×, and an alpha error shows in all three channels. CI attaches the image to the failed display run.

To record a replacement on Linux, use the same SDL3, Mesa and Xvfb packages as CI. From the repository root, after building, run

```sh
export SDL_VIDEO_DRIVER=x11 SDL_VIDEO_FORCE_EGL=1
export LIBGL_ALWAYS_SOFTWARE=1 GALLIUM_DRIVER=llvmpipe
(cd build/tests/gpu && xvfb-run -a ./nn3d_gpu_test --write-golden)
```

Recording writes a review copy and requires the actual GL renderer to identify as llvmpipe. Inspect the old and new images first. If the change is intended, replace the reference and rerun the comparison.

```sh
cp build/tests/gpu/llvmpipe-new.ppm tests/gpu/assets/llvmpipe.ppm
cmake --build build
xvfb-run -a ctest --test-dir build -R nn3d_gpu_test -V
```

A PR that changes a golden shows the before and after images and explains the visible change.

## Run in Chrome

```sh
emcmake cmake -S . -B build-web -DCMAKE_BUILD_TYPE=Release -DNN3D_BUILD_EXAMPLES=OFF
cmake --build build-web --target nn3d_gpu_test
python3 -m http.server 8000 --directory build-web/tests/gpu
```

Open [the harness](http://localhost:8000/nn3d_gpu_test.html) in Chrome. The page and the developer console report each check and the final verdict. The golden comparison is advisory on WebGL unless you open the page with `?strict=1`. Record the browser result in a PR that changes rendering.
