#ifndef NN_GRASS_H
#define NN_GRASS_H

#include "nn3d/render.h"

/* Recommended alpha threshold for the built-in blade mask. */
extern const float GRASS_CUTOFF;

/* A one-metre tuft made of three crossed quads and an original cutout mask.
 * Use these handles in a render_batch_t with grass=true, SCENE_CUTOUT and GRASS_CUTOFF.
 * Instances use positive uniform scale to set height in metres. */
typedef struct {
    mesh_t mesh;
    texture_t texture;
} grass_t;

/* Uploads a reusable tuft in the current GL context. Start with unused storage.
 * Returns RENDER_ERR_GL on upload failure and RENDER_ERR_ARG on a NULL pointer. */
render_status_t grass_init(grass_t *grass);

/* Releases both handles in the owning context. Safe on NULL or empty storage. */
void grass_deinit(grass_t *grass);

#endif /* NN_GRASS_H */
