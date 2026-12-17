#ifndef NN_RENDER_SKIN_H
#define NN_RENDER_SKIN_H

#include "nn3d/render.h"

/* Bind either the palette, a root-weighted bend, or the neutral pose for this draw. */
void render_bind_pose(const renderer_t *renderer, const render_pass_t *pass, size_t slot,
                      int32_t deform, int32_t matrices);

#endif /* NN_RENDER_SKIN_H */
