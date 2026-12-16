#ifndef NN_RENDER_MIRROR_H
#define NN_RENDER_MIRROR_H

#include "nn3d/render.h"

/* Capture the reflected scene without a second surface, timer or presentation.
 * Borrows a private renderer and a reflected pass. Propagates render errors. */
render_status_t render_capture(renderer_t *renderer, const render_pass_t *pass, float height_m);

/* Prepare a borrowed, enabled mirror. Invalid surface arguments, camera or capture
 * errors fail the frame. A successful draw counts in the parent renderer's stats. */
render_status_t mirror_prepare(renderer_t *renderer, const render_pass_t *pass);

/* Submit the prepared surface to the main depth buffer before transparent objects. */
void mirror_submit(renderer_t *renderer, const mirror_surface_t *surface, mat4_t view_projection);

/* Move the near clip boundary of the reflected geometry to the waterline. */
mat4_t mirror_clip(mat4_t view_projection, mat4_t projection, float height_m);

#endif /* NN_RENDER_MIRROR_H */
