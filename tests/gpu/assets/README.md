# Reflection probe fixtures

`probe-split.ppm` and `probe-half-red.ppm` were created for nn3d's GPU tests and
are available under the repository's license. Each is a raw 8 × 8 RGB PPM.
The split face has four black columns and four red columns, with black on
the left. The other face is filled with RGB (128, 0, 0), approximating the
split face's final mip. The GPU test loads the split image as +Z and uses
the half-red image for the other five faces.

Regenerate both files from the repository root with
`python3 tests/gpu/assets/make_probes.py`.
