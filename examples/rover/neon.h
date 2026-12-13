#ifndef ROVER_NEON_H
#define ROVER_NEON_H

#include "nn3d/skybox.h"
#include "nn3d/world.h"

enum { NEON_MODELS = 4 };

typedef struct {
    char name[WORLD_PATH_BYTES];
    gltf_asset_t *asset;
    gltf_gpu_t *gpu;
} neon_model_t;

/* Zero-initialize. The route owns its manifest and uploaded models. */
typedef struct {
    const char *asset_root;
    world_t *world;
    neon_model_t models[NEON_MODELS];
    neon_model_t car;
    skybox_t reflection;
} neon_t;

/* Load and check the authored manifest. Keep asset_root live through neon_deinit. */
bool neon_init(neon_t *route, const char *asset_root);

/* Place the loaded route in a fresh scene. May upload missing models. */
bool neon_place(neon_t *route, scene_t *scene);

/* Add the hero vehicle beneath the existing player node. */
bool neon_place_car(neon_t *route, scene_t *scene, size_t parent);

/* Release assets while the graphics context is still current. */
void neon_deinit(neon_t *route);

/* Label the nearest route sector by world Z in metres. */
const char *neon_sector(float z_m);

#endif
