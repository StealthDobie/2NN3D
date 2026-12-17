#ifndef NN_RENDER_POST_H
#define NN_RENDER_POST_H

#include "nn3d/render.h"

/* Build the engine-owned output pass and query float renderability once per context. */
render_status_t render_output_init(renderer_t *renderer);

/* Redirects scene colour to a texture of the viewport size. Saves the destination
 * for presentation. A capture skips meter setup and history. On failure the
 * original draw framebuffer remains bound. */
render_status_t render_target_begin(renderer_t *renderer, int32_t *out_destination,
                                    const render_pass_t *pass, bool present);

/* Present a borrowed renderer's scene using the validated pass and camera transform.
 * The caller owns the saved framebuffer. No resources are allocated here. */
void render_post_present(renderer_t *renderer, const render_pass_t *pass,
                         int32_t destination, mat4_t view_projection);

/* Releases the programs, timers and targets owned by the stage chain. */
void render_output_deinit(renderer_t *renderer);

#endif /* NN_RENDER_POST_H */
