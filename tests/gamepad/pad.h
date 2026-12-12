#ifndef NN_TEST_PAD_H
#define NN_TEST_PAD_H

#include "nn3d/control.h"

enum { PAD_FORWARD, PAD_STRAFE, PAD_RISE, PAD_X, PAD_Y, PAD_SOUTH, PAD_PULSE, PAD_STOP };

typedef struct {
    scene_t scene;
    physics_world_t physics;
    input_t input;
    control_t control;
    vec3_t position;
    vec3_t angles;
    unsigned presses;
} pad_t;

/* Binds both sticks and three buttons to the test controller. Keep its address stable. */
bool pad_init(pad_t *pad);

/* Advances one kinematic node and counts fresh South presses before the host clears edges. */
bool pad_frame(pad_t *pad, float elapsed_s);

#endif /* NN_TEST_PAD_H */
