The headless half of the engine covers math, scene, physics, terrain, camera, controller,
input state, timestep, paths, OBJ parsing and glTF 2.0 import. It uses libm, stb_image
for image decoding and cgltf for parsing `.gltf` and `.glb` files.

The core tests run without a window. Nothing here includes SDL or OpenGL. Mesh and texture
handles are plain numbers here. `src/gfx` gives them meaning.
