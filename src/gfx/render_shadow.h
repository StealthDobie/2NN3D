#ifndef NN_RENDER_SHADOW_H
#define NN_RENDER_SHADOW_H

#include "nn3d/render.h"

/* Renders occupied casters to a depth map. Disabled passes allocate nothing.
 * Borrows validated arguments. Restores framebuffer bindings and leaves
 * the completed map on the shared shadow texture unit. */
render_status_t render_shadow_map(renderer_t *renderer, const render_pass_t *pass);

/* Resolve receiver locations once for a linked mesh or instance program. */
void render_shadow_cache(render_receiver_t *receiver, shader_t shader);

/* Bind a live renderer's shadow data to the active receiver, excluding its clip matrix. */
void render_shadow_bind(const renderer_t *renderer, const render_receiver_t *receiver,
                        shadow_cfg_t cfg);

/* Releases both owned GL names. Accepts a zeroed renderer. */
void render_shadow_deinit(renderer_t *renderer);

#endif /* NN_RENDER_SHADOW_H */
