#ifndef NN_CAMERA_H
#define NN_CAMERA_H

#include "scene.h"

typedef enum {
    CAMERA_OK = 0,
    CAMERA_ERR_ARG = -1,
    CAMERA_ERR_SCENE = -2,
    CAMERA_ERR_DEGENERATE = -3
} camera_status_t;

/* follow is NN_NONE when the camera node is driven on its own.
 * boom_rad lifts the chase arm. distance_m is the horizontal arm length at boom 0. */
typedef struct {
    size_t node;
    size_t follow;
    float boom_rad;
    float distance_m;
    float height_m;
    float look_height_m;
    float fov_y_rad;
    float near_m;
    float far_m;
} camera_t;

/* Chase offset in the follow node's local frame. +Z sits behind local -Z.
 * Check: boom 0 returns (0, height_m, distance_m). */
vec3_t camera_boom(float boom_rad, float distance_m, float height_m);

/* Pitch/yaw/roll whose TRS forward matches forward. Positive pitch looks up. */
vec3_t camera_euler_from_forward(vec3_t forward);

/* Fills defaults. Node and follow are NN_NONE. Fails with CAMERA_ERR_ARG on NULL. */
camera_status_t camera_init(camera_t *camera);

/* Parents camera_node to follow and switches it to a manual local matrix.
 * Fails with CAMERA_ERR_ARG on NULL. Fails with CAMERA_ERR_SCENE on a bad link. */
camera_status_t camera_attach(camera_t *camera, scene_t *scene, size_t camera_node, size_t follow);

/* Copies the camera world pose into a free root TRS node.
 * scene_update must already have run this frame. */
camera_status_t camera_detach(camera_t *camera, scene_t *scene);

/* Adds mouse pixels into the chase boom. Positive pixels raise the boom. */
camera_status_t camera_add_boom(camera_t *camera, float delta_px);

/* Writes the chase local matrix. No-op while detached. */
camera_status_t camera_update(camera_t *camera, scene_t *scene);

/* View matrix from the camera node's world pose. */
camera_status_t camera_view(const camera_t *camera, const scene_t *scene, mat4_t *out_view);

/* Perspective from the camera frustum. Fails with CAMERA_ERR_ARG on a bad aspect. */
camera_status_t camera_projection(const camera_t *camera, mat4_t *out_projection, float aspect);

#endif /* NN_CAMERA_H */
