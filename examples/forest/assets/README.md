# Station 07 asset sources

KITE 07 was created by Codex for Eddie and is distributed under the
[MIT license](LICENSE) by the KITE 07 contributors. The original
[generator project record](https://github.com/splitdaai/420NN3D-Asset-Generator/issues/50)
covers the design and reference studies. Kite07.blend is the editable detailed model.
The game uses the existing compact export. Run in this folder with Blender 5.2 to regenerate
the source and compact mesh respectively.

    blender -b --python-exit-code 1 -P kite.py -- all
    blender -b --python-exit-code 1 -P kite.py -- lite

templates.npz contains geometry generated for this project by Codex using splitdaai's
[420NN3D Asset Generator at cd9622f](https://github.com/splitdaai/420NN3D-Asset-Generator/tree/cd9622f).
The generator repository requires access. Only generated fir, boulder and unit block data
are included. No generator implementation or outside asset library is bundled.
To regenerate from the repository root with that checkout available, run

    blender -b --factory-startup --python-exit-code 1 -P examples/forest/templates.py -- /path/to/420NN3D-Asset-Generator

The scene layout, plant atlas and generated environment data are original project assets
under the [project MIT license](../../../LICENSE). The build runs
[prepare.py](../prepare.py) to assemble the terrain, station and vegetation and unpack
the fixed Blender export. This reader assumes the attribute layout of the supplied file.
It is not a general glTF importer.
