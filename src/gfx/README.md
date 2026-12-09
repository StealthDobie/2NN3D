The only code that includes OpenGL, always through `gl.h`. Stay inside the calls shared by OpenGL 3.3 core and OpenGL ES 3.0 so the web build works. `glsl.c` holds the built-in shader sources without a `#version` line; `shader.c` prepends the dialect.

Games enable directional shadows through `render_env_t.shadow`. Set `center` in world coordinates.
The cube extends `radius_m` in both directions along each light-space axis. The 1024 × 1024 depth map
uses the same light direction as the material shader. A smaller radius concentrates the
available texels. Use a normalized depth bias to suppress self-shadowing and a strength
from zero (disabled) to one (no direct light in shadow). Outside the map, lighting is unchanged.

A game can compile its own fullscreen fragment shader with `render_post_init`. Declare
`in vec2 v_uv` and `uniform sampler2D u_scene` to sample the scene colour at normalized
coordinates, with the origin at bottom left. Pass the initialized effect in
`render_pass_t.post`. The renderer draws the sky, meshes and optional collider lines into
an RGBA8 colour texture with a depth attachment, then draws the shaded colour to the
original destination. Draw HUD elements afterwards. The offscreen target resizes with the
viewport and is released by `render_deinit`. A NULL effect bypasses the pass and needs no
offscreen allocation. Call `render_post_deinit` before releasing the GL context.
