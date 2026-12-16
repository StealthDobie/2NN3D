# Northfall foreground art

The checked-in scene uses existing runtime exports. It contains a static decorative mesh and
a neutral placeholder texture. Custom glove and sleeve art stays outside the repository. No Blender editing or new modeling is required.

## Sources

* Kenney, [Blaster Kit 2.1](https://kenney.nl/assets/blaster-kit), [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/).
  The [archived distribution](https://github.com/rokasjasonas/openfire/tree/7259140487946532af8310723392cca34a4fb0bb/assets/kenney/blaster-kit)
  includes the original [license](https://github.com/rokasjasonas/openfire/blob/7259140487946532af8310723392cca34a4fb0bb/assets/kenney/blaster-kit/License.txt).
  The foreground uses the static exterior artwork from the first mesh of variant C with
  a new charcoal and warm grey palette. Source files are in the package's GLB format directory.
* MakeHuman Community, MPFB 2.0.17 bundled base geometry,
  [CC0 core asset terms](https://static.makehumancommunity.org/about/license.html).
  The workspace's QUARANTINE artists adapted the hands, seams, cloth, pose and jacket.
  The optional local conversion reuses two pre-existing hand and sleeve groups and
  their cloth atlas. These custom assets are not licensed here for redistribution. See QUARANTINE/ASSET_CREDITS.md and
  QUARANTINE/design/README.md in the original workspace. The
  [Blaze Royale credits](https://github.com/splitdaai/blaze-royale/blob/53c44cf/models/CREDITS.md)
  document the shared glove source. The source projects require access.
* Northfall's material remapping, placement and draw-buffer conversion are distributed
  under the [project license](../../../LICENSE).

## Regeneration

The regular build only needs the supplied hands.npz and hands.jpg and runs prepare.py.
To refresh the compressed geometry from both original exports, put blaster-c.glb and
colormap.png together in a staging directory. Run from this folder with Python, NumPy
and Pillow installed.

    python bake.py - /path/to/staging .
    python prepare.py /path/to/output

For an authorized local export including the gloves, supply a separate output directory.

    python bake.py /path/to/QUARANTINE /path/to/staging /path/to/local-art
    python prepare.py /path/to/output /path/to/local-art

The conversion reads the fixed layouts of these exports. It does not load arbitrary glTF.
