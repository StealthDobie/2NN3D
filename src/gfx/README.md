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

## Specular probes and baked occlusion

Pass a live skybox in `render_pass_t.reflection_probe` and set `env.reflection_strength`
to mix its radiance into GGX specular. The probe can also be the visible skybox. A missing
probe or zero strength keeps the flat or daylight specular term. Reflections sample the
cubemap along the view reflection vector, with roughness selecting a blurrier mip. This
models distant environments without rendering the scene into a probe every frame.

For packed linear RGB maps, set the material's `occlusion_strength` to apply red as baked
ambient occlusion. Green remains roughness and blue remains metallic. The red channel
only changes indirect diffuse and specular light. glTF uses this path when the occlusion
and metallic-roughness properties name the same texture and base UV set.

## Visual settings

Set `render_pass_t.visual` to a live `visual_settings_t` from `visual_defaults()`.
The renderer borrows the settings and derives a temporary pass. A NULL pointer
keeps the original lighting and material path. Floats use the closed interval
[0, 1]. Invalid gains, duplicate targets and stale node references return
`RENDER_ERR_ARG` before a draw.

- The scene surface sets wetness, film, droplets, moss, metal response,
  roughness, contact shadows, detail, emission, spill, two relief gains and
  five light transport gains on meshes and instances. Shadows require a shadow map.
  Emission scales authored emissive surfaces. Spill uses emissive proxies.
- To customize one regular or skinned mesh, capture its `nn_ref_t` from
  the presented scene. Copy the shared surface into a `visual_override_t`,
  change the desired fields, then pass the array through `overrides` and
  `override_count`. Refresh this copy when the shared mix changes. Recapture
  references after rebuilding the scene. An instance batch shares one finish.
- Sun intensity and direction, sky, fill, rim and haze affect the scene.
  Exposure multiplies the host exposure by 0.25 to 4. Bloom needs a floating
  target. The display pass handles the tone curve, colour grade, lens effects
  and screen-space shafts before the HUD.
- With a borrowed mirror, the scene settings select its preset, strength,
  Fresnel response, glints, wind, waves, displacement and tap ripple gain.
  Update the mirror time in seconds and set its active tap position and time
  to animate a local disturbance. Zero mirror strength skips the capture.
  Displacement deforms the visible surface above a flat reflection plane.
- With a borrowed radiance field, baked light, one live bounce and specular
  rays use the active surface's gains. Supply scene-specific proxies as
  described below. Water animation and display grading do not invalidate
  still reflections. Changing a reflected object's finish does.

## Wind on authored surfaces

Supply unique scene references in `pass.wind_nodes` and `pass.wind_node_count` for
unskinned meshes. In each level of detail, compute tangents first. Then pack
`TEXCOORD_0.x = round(255 * bend) + clamp(u, 0, 0.9999)` in a float attribute.
Use zero bend at roots and one at flexible tips. V stays unchanged. Ordinary
meshes outside this list retain their original texture coordinates.

Set `env.wind_dir` in world XZ, `env.wind_strength_m` to peak tip movement in
metres and `env.wind_time_s` to simulation time. Keep the list bound when calm
so the shader decodes the UVs. Active movement requires an invertible world
transform. Colour, shadow and mirror draws share the bend. Changing the wind
time refreshes an active reflection, while still air allows capture reuse.

## Environment and camera

All the additional gains below are optional. Zero leaves the operation disabled.

- `surface.microrelief` perturbs the normal using derivative-filtered detail.
  `surface.crevice` darkens small cavities. Supply a glTF normal map and
  metallic-roughness texture for authored material variation.
- `surface.bounce` adds indirect light exchanged between the live radiance
  proxies. `surface.probes` spreads specular response over proxy directions
  with a roughness-dependent lobe. Use a populated `pass.radiance` for both.
  The sphere approximation can miss thin geometry or indirect occlusion.
- `volumetrics` integrates six samples of local mist over the nearest 54 m.
  `cloudshadow` moves the sky field and the shadows it casts. Supply elapsed
  seconds in `pass.time_s`. The mirror updates for each new cloud phase at
  8 Hz, including with a stationary camera. A zero shadow gain keeps the
  phase fixed. A clear analytic sky contributes no cloud shadows.
- Call `mirror_set_bed(mirror, terrain, albedo)` with the terrain's live
  colour texture. The mirror copies the height samples and borrows the
  texture. Refresh the snapshot when the terrain changes. `absorption`
  controls wavelength-dependent loss along the light path and `shallows`
  adds refracted bed colour and contact ripples. Passing a null terrain
  removes the bed. The reflection remains a separate planar capture.
- `adaptation` weights a centre-weighted automatic correction within two
  stops. Pass a progressing `time_s` for temporal smoothing. `diffusion`
  softens bright transitions before tone mapping. `shoulder` compresses
  peaks above 0.5 while preserving RGB ratios. Use a floating-point target
  for highlight headroom. False-colour metering skips these camera effects.

## Planar mirrors

Create a `mirror_t` once with `mirror_create`. Supply it in a `mirror_surface_t` with
a world-space centre and positive half extent, then set `render_pass_t.mirror`.
The horizontal square faces up. The reflected view clips geometry below the surface.
The mirror receives linear scene colour before the main display effects.
Release it with `mirror_destroy` before closing the graphics context.

The long edge is one third of the viewport's long edge, capped at 640 pixels.
Quality is the zero-initialised preset. It permits 0.35 pixels of drift from
the last capture. Performance allows 0.75 pixels. Ultra draws every frame.
Translation, a new projection or a changed scene triggers a full refresh.
Increment the surface revision after edits to in-place GPU resources. Ripple time
can advance without invalidating a capture. Instance batches, more than 32 local
lights, more than four skins or over 64 joints per skin force a fresh draw.
Use `mirror_stats` to read the capture dimensions, draw count and reuse count.

## Local indirect lighting

Initialise a `radiance_field_t` to zero. Call `radiance_bake` on the render thread
with a cubic region, incoming sun direction, linear sun colour and one to four
spheres approximating nearby surfaces. The field owns a 32 × 1024 atlas
of 32³ light samples. Rebuild it when the static layout or baked lighting changes.
A failed rebake preserves the previous field. Call `radiance_deinit` before shutdown.

Pass a borrowed `radiance_pass_t` through `render_pass_t.radiance`. Each gain is
independent and ranges from zero to one. Baked light samples the stored diffuse
field. Real-time GI evaluates one diffuse bounce from the spheres under current
sunlight. Traced reflections use the nearest sphere hit along a reflected camera
ray and fade the silhouette with material roughness. Thin objects and detailed
outlines require a more accurate representation. Use a planar mirror for a
horizontal surface that needs the actual scene. Omit both pass pointers to keep
the original rendering path.

## Edge and texture filtering

Set `render_pass_t.samples` to 0 (default), `RENDER_MSAA_2X` or `RENDER_MSAA_4X`.
Only the offscreen scene requests multisampling. Check `renderer_t.scene_samples`
after drawing for the actual count. WebGL can round two up to four, or return zero
if the colour and depth formats share no count. The renderer resolves in linear
light before bloom, so a partially covered bright highlight can still approach white.

Set `pass.fxaa` to filter edges after display mapping. The output timer includes FXAA.
Both edge filters can run together. Game effects and the HUD follow them.

For detail at shallow angles, call `texture_set_anisotropy(texture, 8)` on a mipmapped
2D texture and read the applied value with `texture_anisotropy(texture)`. The request
is capped at `texture_anisotropy_limit()`, which returns one without extension support.
Set zero or one to restore ordinary trilinear filtering.

## Bloom and game effects

The order is scene, MSAA resolve, linear bloom, exposure and display mapping, FXAA,
game stages, then HUD. Set `env.bloom_strength` between zero and one. Try 0.05 for a subtle glow.
Zero skips bloom completely. A scene in RGBA8 also skips it. The first float-capable
request builds two programs. Five 13-tap downsample levels use Karis weights at the
first level only. Five tent-filter upsample draws average the levels and mix the result
into the full-resolution scene. There is no brightness cutoff.

Build each game fragment shader with render_post_init. The inputs are sampler2D u_scene
in display-referred sRGB, vec2 u_resolution in output pixels and float u_time in seconds
from pass.time_s. The normalized coordinate in vec2 v_uv starts at bottom left. Use
textureSize(u_scene, 0) to read the source dimensions. Write an out vec4. Release each
program with render_post_deinit before destroying the context.

Pass a borrowed array of up to RENDER_GAME_STAGES entries in pass.stages and set
pass.stage_count. Each entry chooses a program, an input and a positive integer divisor.
RENDER_PREVIOUS samples the preceding result. RENDER_DISPLAY samples the display image
after any FXAA and before game effects. Viewport dimensions divide by the divisor,
rounding up. The optional pass.post runs last at full size and samples the preceding
result. Without it the last array entry must have divisor one. The renderer reuses
intermediate targets by size and format. It owns their GL names until replacement
or render_deinit.

Set pass.measure_stages to query elapsed GPU time for bloom, output and the game effects
together as three independent groups. This takes precedence over measure_gpu because
elapsed queries cannot nest. The fifth profiler row shows the last completed results
in milliseconds and N/A when unavailable. Leave both flags off during external queries.

## GGX materials

Start with `scene_material_default()` and assign the result with `scene_set_material`.
The default is a rough white non-metal. A tint-only initializer keeps Lambert shading.
For a custom indexed mesh, split mirrored UV seams and call `mesh_cpu_tangents` before
upload. The OBJ, glTF and terrain builders already supply tangent frames.

Use a base colour texture in `TEXTURE_SRGB` and a linear RGB tint. Set `metallic` and
`roughness` from zero to one. A packed `TEXTURE_LINEAR` map multiplies the factors by
blue and green respectively. Set both factors to one to use the packed values directly.
The shader clamps perceptual roughness to 0.089 to reduce specular aliasing. Direct light
uses GGX with height-correlated Smith visibility and Schlick Fresnel.

Without daylight, set `env.ambient` for diffuse light and `env.sky_ambient` for the flat
specular contribution. With `pass.daylight` set, both use the ground and zenith colours
blended according to the mapped normal. Adjust `env.sky_intensity` to scale both together
with the sky. Emission stays independent of light and shadow.

Supply a tangent-space normal map in `TEXTURE_LINEAR`. A flat texel is (128, 128, 255).
`normal_scale` scales the X and Y components, with zero restoring the mesh normal.
For emission, set a linear `emissive` colour and a positive `emissive_strength`. An
optional `TEXTURE_SRGB` emissive map multiplies the result, including in shadow.
The scene borrows all texture handles. Keep them live until the material is removed.
