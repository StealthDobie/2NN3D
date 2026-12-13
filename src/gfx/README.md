The only code that includes OpenGL, always through `gl.h`. Stay inside the calls shared by OpenGL 3.3 core and OpenGL ES 3.0 so the web build works. `glsl.c` holds the built-in shader sources without a `#version` line; `shader.c` prepends the dialect.

Games enable directional shadows through `render_env_t.shadow`. Set `center` in world coordinates.
The cube extends `radius_m` in both directions along each light-space axis. The 1024 × 1024 depth map
uses the same light direction as the material shader. A smaller radius concentrates the
available texels. Use a normalized depth bias to suppress self-shadowing and a strength
from zero (disabled) to one (no direct light in shadow). Outside the map, lighting is unchanged.

## Scene light and display output

Choose `TEXTURE_SRGB` for albedo or sky images. Numeric maps use `TEXTURE_LINEAR`.
Both texture loaders take this final argument. Alpha remains linear in both cases.
Use `color_linear_rgb` for scene constants authored on a display. Leave HUD colours in sRGB.

The renderer draws to RGBA16F with a depth attachment. On WebGL 2 it explicitly enables
`EXT_color_buffer_float` on the active context. If that fails it logs a note and uses linear
RGBA8, where bright values clip before the output pass. Set `render_pass_t.force_rgba8` to
exercise that path. Targets resize with the viewport and are released by `render_deinit`.

Set a white sun with `sun_color = {1, 1, 1}` and choose independent `sun_intensity`, ambient
and `sky_intensity` values. Intensities use relative linear units. Set exposure to 1 for
neutral gain. Zero produces black. The default Narkowicz ACES fit and optional minimal
AgX curve compress highlights. `RENDER_TONE_NONE` skips the curve and retains sRGB encoding.
The engine adds deterministic interleaved gradient noise below half of an 8-bit step.

A game can compile its own fullscreen fragment shader with `render_post_init`. Declare
`in vec2 v_uv` and `uniform sampler2D u_scene` to sample display-space sRGB at normalized
coordinates, with the origin at bottom left. Set `render_pass_t.post` to the initialized
effect. A NULL effect skips the second target and fullscreen draw. Draw the HUD afterwards.
Call `render_post_deinit` before releasing the GL context.
