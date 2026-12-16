#ifndef NN_GFX_RENDER_INSTANCES_H
#define NN_GFX_RENDER_INSTANCES_H

#include "render_day.h"

/* Creates the shader and streaming buffers, releasing partial results on failure. */
render_status_t render_instances_init(render_instances_t *state);

/* Releases the instance handles while their context is current. */
void render_instances_deinit(render_instances_t *state);

/* Checks borrowed spans before changing the framebuffer or any GL state. */
render_status_t render_instances_validate(const render_pass_t *pass);

/* Bind shared surface controls on the active mesh or instance program.
 * All inputs are required and borrowed for this draw. */
void render_bind_surfaces(renderer_t *renderer, const render_pass_t *pass,
                          const radiance_uniforms_t *radiance, int32_t location);

/* Issues visible runs with depth writes on, before the transparent queue. */
void render_instances_draw(renderer_t *renderer, const render_pass_t *pass, mat4_t view_proj,
                           const render_day_view_t *day);

#endif /* NN_GFX_RENDER_INSTANCES_H */
