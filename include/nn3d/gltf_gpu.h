#ifndef NN_GLTF_GPU_H
#define NN_GLTF_GPU_H

#include "nn3d/gltf.h"

/* Uploads the asset once in a current graphics context. The asset must outlive the upload.
 * On failure *out is NULL. */
gltf_status_t gltf_gpu_create(gltf_gpu_t **out, const gltf_asset_t *asset);

/* Releases GPU resources with their context current. Accepts NULL. */
void gltf_gpu_destroy(gltf_gpu_t *gpu);

#endif /* NN_GLTF_GPU_H */
