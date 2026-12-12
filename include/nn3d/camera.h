#ifndef NN_CAMERA_H
#define NN_CAMERA_H

#include "nn3d/physics.h"
#include "nn3d/scene.h"

typedef enum {
    CAMERA_OK = 0,
    CAMERA_ERR_ARG = -1,
    CAMERA_ERR_SCENE = -2,
    CAMERA_ERR_DEGENERATE = -3
} camera_status_t;

/* Vertical field of view and the clip planes. */
typedef struct {
    float fov_y_rad;
    float near_m;
    float far_m;
} camera_lens_t;

/* The chase arm. distance_m is the horizontal arm length at boom 0.
 * height_m lifts the arm's root and look_height_m the point it aims at.
 * boom_per_px turns look pixels into boom radians inside the two limits. */
typedef struct {
    float distance_m;
    float height_m;
    float look_height_m;
    float boom_min_rad;
    float boom_max_rad;
    float boom_per_px;
    float clearance_m;  /* Inflates obstacles along the boom. */
    float min_length_m; /* Fallback eye distance when a body already overlaps the target. */
    size_t terrain_samples;
    float extension_s; /* Seconds to extend a full boom. Zero restores it instantly. */
} camera_chase_t;

typedef struct {
    camera_lens_t lens;
    camera_chase_t chase;
} camera_cfg_t;

/* follow.slot is NN_NONE when the camera node is driven on its own.
 * boom_rad lifts the chase arm and stays inside the chase limits. */
typedef struct {
    camera_cfg_t cfg;
    nn_ref_t node;
    nn_ref_t follow;
    float boom_rad;
    float extension; /* Last successful eye distance as a fraction of the full boom. */
} camera_t;

/* Optional collision sources. World matrices must be current. */
typedef struct {
    const terrain_t *terrain;
    const physics_world_t *world;
} camera_obstacles_t;

/* Chase offset in the follow node's local frame. +Z sits behind local -Z.
 * Check: boom 0 returns (0, height_m, distance_m). */
vec3_t camera_boom(float boom_rad, float distance_m, float height_m);

/* Pitch/yaw/roll whose TRS forward matches forward. Positive pitch looks up. */
vec3_t camera_euler_from_forward(vec3_t forward);

/* Stores the configuration with the boom at its minimum. Both reference
 * slots start at NN_NONE. Fails with CAMERA_ERR_ARG on NULL, a lens whose planes or
 * field of view are not positive and ordered, reversed boom limits, negative clearance,
 * nonpositive minimum length or zero terrain samples. */
camera_status_t camera_init(camera_t *camera, camera_cfg_t cfg);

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

/* Updates a chase camera against optional terrain and root-body obstacles. The scene's
 * world matrices must be current. The followed body is excluded. No-op in free flight. */
camera_status_t camera_update_obstructed(camera_t *camera, scene_t *scene,
                                         const terrain_t *terrain, const physics_world_t *world);

/* Retracts immediately to the safe distance. Extends by elapsed_s / extension_s per frame.
 * Terrain can shorten the eye distance below min_length_m. A target at or below terrain
 * clearance has no safe segment: the eye stays on the target with the nominal look direction.
 * A zero elapsed time still handles a new obstacle. Invalid elapsed time returns CAMERA_ERR_ARG. */
camera_status_t camera_step_chase(camera_t *camera, scene_t *scene, camera_obstacles_t obstacles,
                                  float elapsed_s);

/* After scene_interpolate, shorten the displayed boom if the interpolated target or
 * obstacles require it. Updates presentation matrices without advancing camera recovery
 * or changing the simulation. No-op in free flight. */
camera_status_t camera_clamp_chase(const camera_t *camera, scene_t *presentation,
                                   camera_obstacles_t obstacles);

/* View matrix from the camera node's world pose. */
camera_status_t camera_view(const camera_t *camera, const scene_t *scene, mat4_t *out_view);

/* Perspective from the camera frustum. Fails with CAMERA_ERR_ARG on a bad aspect. */
camera_status_t camera_projection(const camera_t *camera, mat4_t *out_projection, float aspect);

#endif /* NN_CAMERA_H */
