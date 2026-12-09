#ifndef NN_CONTROL_H
#define NN_CONTROL_H

#include "input.h"
#include "physics.h"

typedef enum {
    CONTROL_OK = 0,
    CONTROL_ERR_ARG = -1,
    CONTROL_ERR_SCENE = -2,
    CONTROL_ERR_PHYSICS = -3
} control_status_t;

typedef enum {
    CONTROL_DRIVE_PHYSICS = 0,
    CONTROL_DRIVE_KINEMATIC = 1
} control_drive_t;

/* scene, physics, and input are borrowed. body is NN_NONE in kinematic mode.
 * Physics mode drives a root body. Kinematic mode writes the node directly. */
typedef struct {
    scene_t *scene;
    physics_world_t *physics;
    input_t *input;
    size_t node;
    size_t body;
    control_drive_t drive;
} control_t;

/* Planar wish direction. +forward moves along planar_forward.
 * +strafe moves along planar_forward × up. Length is at most 1. */
vec3_t control_wish_dir(vec3_t planar_forward, float forward, float strafe);

/* Free-camera wish direction. Rise is world up, not camera up. */
vec3_t control_fly_dir(vec3_t forward, float forward_axis, float strafe, float rise);

/* Borrows the three contexts. Starts unattached. */
control_status_t control_init(control_t *control, scene_t *scene,
                              physics_world_t *physics, input_t *input);

/* Binds the controller to a node. Physics mode also binds a body. */
control_status_t control_attach(control_t *control, size_t node, size_t body,
                                control_drive_t drive);

/* Applies mouse look to the bound node. Call before scene_update. */
control_status_t control_turn(control_t *control);

/* Applies movement. Call after scene_update so the forward matches the turn.
 * dt_s is the simulation step in seconds. */
control_status_t control_drive(control_t *control, float dt_s);

#endif /* NN_CONTROL_H */
