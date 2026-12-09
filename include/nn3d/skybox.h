#ifndef NN_SKYBOX_H
#define NN_SKYBOX_H

#include "nn3d/mesh.h"
#include "nn3d/texture.h"

typedef enum {
    SKYBOX_OK = 0,
    SKYBOX_ERR_ARG = -1,
    SKYBOX_ERR_MESH = -2,
    SKYBOX_ERR_TEXTURE = -3,
    SKYBOX_ERR_ALLOC = -4
} skybox_status_t;

/* mesh is the unit cube. texture is the cubemap. Both are owned here. */
typedef struct {
    mesh_t mesh;
    texture_t texture;
} skybox_t;

/* Empty handles. Does not touch the device. */
skybox_t skybox_empty(void);

/* Uploads the sky cube from six face files.
 * paths holds TEXTURE_CUBE_FACES files in +X, -X, +Y, -Y, +Z, -Z order.
 * Fails with SKYBOX_ERR_ARG on a NULL argument, SKYBOX_ERR_ALLOC on malloc
 * failure, SKYBOX_ERR_MESH when the cube upload fails, SKYBOX_ERR_TEXTURE
 * when a face fails. A failure leaves *out empty. */
skybox_status_t skybox_load(skybox_t *out, const char *const *paths);

/* Draws the cube. The sky program is already current. Depth and culling are the caller's. */
void skybox_draw(const skybox_t *sky);

/* Deletes the cube and the cubemap. Safe on an empty skybox. */
void skybox_deinit(skybox_t *sky);

#endif /* NN_SKYBOX_H */
