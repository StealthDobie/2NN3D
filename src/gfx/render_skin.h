#ifndef NN_RENDER_SKIN_H
#define NN_RENDER_SKIN_H

#include "nn3d/render.h"

/* Look up a node in the current draw's validated palette index. NULL selects bind pose. */
const render_skin_t *render_skin_at(const renderer_t *renderer, const render_pass_t *pass,
                                    size_t slot);

/* Set both the skin switch and any active matrix array for the current program. */
void render_bind_skin(int32_t enabled, int32_t matrices, const render_skin_t *skin);

#endif /* NN_RENDER_SKIN_H */
