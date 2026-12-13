#ifndef NN_GFX_GLSL_H
#define NN_GFX_GLSL_H

/* glsl.h: the renderer's built-in program sources. Internal to gfx.
 * Sources carry no #version line; shader_build prepends the dialect. */

/* Lit, textured mesh. Uniforms: u_mvp, u_normal, u_albedo, u_light_dir,
 * u_tint, u_ambient, u_sun. */
extern const char GLSL_MESH_VERT[];
extern const char GLSL_MESH_FRAG[];

/* Opaque or alpha-tested instanced surfaces with optional wind. */
extern const char GLSL_INSTANCE_VERT[];
extern const char GLSL_INSTANCE_FRAG[];

/* Depth-only alpha-tested casters. */
extern const char GLSL_CUTOUT_VERT[];
extern const char GLSL_CUTOUT_FRAG[];

/* Cubemap sky drawn at the far plane. Uniforms: u_view_proj, u_sky, u_sky_intensity. */
extern const char GLSL_SKY_VERT[];
extern const char GLSL_SKY_FRAG[];

/* Fullscreen analytic sky. Its gradient and sun are shared with the mesh fog. */
extern const char GLSL_DAY_VERT[];
extern const char GLSL_DAY_FRAG[];

/* Threshold-free downsample and tent reconstruction for the linear scene. */
extern const char GLSL_BLOOM_DOWN[];
extern const char GLSL_BLOOM_UP[];

/* Flat-coloured lines. Uniforms: u_mvp, u_color. */
extern const char GLSL_LINE_VERT[];
extern const char GLSL_LINE_FRAG[];

#endif /* NN_GFX_GLSL_H */
