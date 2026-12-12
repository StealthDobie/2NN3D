#ifndef NN_GLTF_GPU_INTERNAL_H
#define NN_GLTF_GPU_INTERNAL_H

#include "nn3d/gltf.h"

/* An upload owns its handles. Scene placement borrows them by asset index. */
struct gltf_gpu {
    const gltf_asset_t *asset;
    mesh_t *meshes;
    texture_t *images;
    texture_t white;
};

#endif /* NN_GLTF_GPU_INTERNAL_H */
