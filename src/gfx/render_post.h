#ifndef NN_RENDER_POST_H
#define NN_RENDER_POST_H

#include "nn3d/render.h"

/* Redirects scene colour to a texture of the viewport size. Saves the destination
 * for presentation. On failure the original draw framebuffer remains bound. */
render_status_t render_target_begin(render_target_t *target, int32_t *out_destination,
                                    const render_pass_t *pass);

/* Applies a borrowed game program to the scene colour on the saved destination. */
void render_post_present(const renderer_t *renderer, const render_post_t *post,
                         int32_t destination);

/* Releases all owned target attachments. Safe on a zeroed target. */
void render_target_deinit(render_target_t *target);

#endif /* NN_RENDER_POST_H */
