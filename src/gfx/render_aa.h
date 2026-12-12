#ifndef NN_RENDER_AA_H
#define NN_RENDER_AA_H

#include "nn3d/render.h"

/* Prepare optional FXAA and bind the single- or multisample scene draw framebuffer. */
render_status_t render_aa_begin(renderer_t *renderer, const render_pass_t *pass);

/* Resolve linear colour before any stage samples the scene. Preserve the read binding. */
void render_aa_resolve(renderer_t *renderer);

/* Free cached multisample attachments and the optional FXAA program. */
void render_aa_deinit(renderer_t *renderer);

#endif /* NN_RENDER_AA_H */
