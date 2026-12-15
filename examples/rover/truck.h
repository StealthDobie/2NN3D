#ifndef ROVER_TRUCK_H
#define ROVER_TRUCK_H

#include "nn3d/gltf.h"
#include "nn3d/input.h"
#include "nn3d/physics.h"
#include "nn3d/terrain.h"

enum { TRUCK_FL, TRUCK_FR, TRUCK_RL, TRUCK_RR, TRUCK_WHEELS };

typedef struct {
    nn_ref_t shell;
    nn_ref_t wheels[TRUCK_WHEELS];
    float heading_rad;
    float orbit_rad;
    float steer_rad;
    float spin_rad[TRUCK_WHEELS];
    float speed_mps;
} truck_t;

/* The rigid sphere is centred on the player. The sprung shell is a child of that node. */
extern const float TRUCK_RADIUS_M;

/* Instance the single-root truck and find its four direct pivot children by axle position.
 * Discard the scene on failure. The caller owns the model and its GPU upload. */
bool truck_attach(truck_t *truck, scene_t *scene, size_t player,
                  const gltf_asset_t *model, const gltf_gpu_t *gpu);

/* Apply a signed drive axis, right-positive steering and handbrake before physics_step.
 * The body and the player's scene node are the live pair created by demo_add_player. */
bool truck_drive(truck_t *truck, physics_world_t *world, size_t body, const input_t *input,
                 float dt_s);

/* Fit suspension to terrain and advance wheel rolls after physics. Zero dt resets the rig. */
bool truck_pose(truck_t *truck, physics_world_t *world, size_t body, const terrain_t *terrain,
                float dt_s);

#endif
