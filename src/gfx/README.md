The only code that includes OpenGL, always through `gl.h`. Stay inside the calls shared by OpenGL 3.3 core and OpenGL ES 3.0 so the web build works. `glsl.c` holds the built-in shader sources without a `#version` line; `shader.c` prepends the dialect.

Games enable directional shadows through `render_env_t.shadow`. Set `center` in world coordinates.
The cube extends `radius_m` in both directions along each light-space axis. The 1024 × 1024 depth map
uses the same light direction as the material shader. A smaller radius concentrates the
available texels. Use a normalized depth bias to suppress self-shadowing and a strength
from zero (disabled) to one (no direct light in shadow). Outside the map, lighting is unchanged.
