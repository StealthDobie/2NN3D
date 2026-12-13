# Neon Switchback surface maps

- Asphalt Track by Dimitrios Savva. CC0 1.0. Original scan width 2 m. [Poly Haven source](https://polyhaven.com/a/asphalt_track)
- Concrete Tile Facade by Charlotte Baglioni. CC0 1.0. Original scan width 2.1 m. [Poly Haven source](https://polyhaven.com/a/concrete_tile_facade)

The scans were resized to 512 × 512. Albedo is sRGB. The OpenGL normal maps and
packed AO, roughness and metallic maps use linear data. Metallic is zero
for both surfaces. The asphalt roughness map adds periodic wetter and drier
areas to the scan's roughness variation.


To reproduce the road pack and facade maps, place the 1K JPG diffuse, OpenGL normal,
and ARM images from both sources in a scratch folder. Keep the original names
ending in _diff_1k.jpg, _nor_gl_1k.jpg and _arm_1k.jpg. From that folder run
`python3 -B /path/to/examples/rover/tools/neon_surface_maps.py` with Pillow installed.
The outputs are written to ready/. The default runtime reads road.pack. The glTF
facades read the concrete images using paths adjoining the GLB files.
