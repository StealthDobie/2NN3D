#ifndef NN_GLTF_INTERNAL_H
#define NN_GLTF_INTERNAL_H

#include "nn3d/gltf.h"

/* A manual pose uses matrix. A TRS pose uses position, rotation and scale.
 * The parent is NN_NONE or a lower index in the asset's node array. */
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

struct gltf_asset {
    gltf_info_t info;
    gltf_node_t *nodes;
    gltf_mesh_t *meshes;
    gltf_image_t *images;
};

#endif /* NN_GLTF_INTERNAL_H */
