#ifndef NN_GLTF_INTERNAL_H
#define NN_GLTF_INTERNAL_H

#include "nn3d/gltf.h"

typedef struct {
    scene_pose_t pose;
    mat4_t matrix;
    vec3_t position;
    quat_t rotation;
    vec3_t scale;
    size_t parent;
    size_t first_mesh;
    size_t mesh_count;
} gltf_node_t;

typedef struct {
    uint8_t *pixels;
    int32_t width_px;
    int32_t height_px;
} gltf_image_t;

struct gltf_asset {
    gltf_info_t info;
    gltf_node_t *nodes;
    gltf_mesh_t *meshes;
    gltf_image_t *images;
};

struct gltf_gpu {
    const gltf_asset_t *asset;
    mesh_t *meshes;
    texture_t *images;
    texture_t white;
};

#endif /* NN_GLTF_INTERNAL_H */
