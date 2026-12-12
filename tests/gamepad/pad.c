/* Shared bindings and motion for the interactive and headless checks. */

#include "pad.h"

static const input_axis_bind_t PAD_AXES[] = {
    { PAD_FORWARD, INPUT_SOURCE_PAD_FORWARD, INPUT_KEY_NONE, INPUT_KEY_NONE },
    { PAD_STRAFE, INPUT_SOURCE_PAD_LEFT_X, INPUT_KEY_NONE, INPUT_KEY_NONE },
    { PAD_X, INPUT_SOURCE_PAD_RIGHT_X, INPUT_KEY_NONE, INPUT_KEY_NONE },
    { PAD_Y, INPUT_SOURCE_PAD_RIGHT_Y, INPUT_KEY_NONE, INPUT_KEY_NONE }
};

static const input_edge_bind_t PAD_EDGES[] = {
    { PAD_SOUTH, INPUT_PAD_SOUTH },
    { PAD_PULSE, INPUT_PAD_WEST }, { PAD_PULSE, INPUT_KEY_R },
    { PAD_STOP, INPUT_PAD_EAST }, { PAD_STOP, INPUT_KEY_0 }
};

static const input_map_t PAD_MAP = {
    .axes = PAD_AXES, .axis_count = sizeof(PAD_AXES) / sizeof(PAD_AXES[0]),
    .edges = PAD_EDGES, .edge_count = sizeof(PAD_EDGES) / sizeof(PAD_EDGES[0]),
    .left_stick = { .inner = 0.2f }, .right_stick = { .inner = 0.2f }
};

static const control_tuning_t PAD_TUNING = {
    .fly_mps = 4, .pitch_limit_rad = 1
};

static const control_pad_look_t PAD_LOOK = { .yaw_rad_s = 2, .pitch_rad_s = 1 };

bool pad_init(pad_t *pad)
{
    size_t node = NN_NONE;
    control_cfg_t cfg = {
        .input = &pad->input,
        .scene = &pad->scene,
        .physics = &pad->physics,
        .actions = { PAD_FORWARD, PAD_STRAFE, PAD_RISE, PAD_X, PAD_Y, PAD_SOUTH },
        .tuning = PAD_TUNING,
        .pad_look = PAD_LOOK
    };
    pad->presses = 0;
    pad->position = vec_zero();
    pad->angles = vec_zero();
    return input_init(&pad->input, PAD_MAP) == INPUT_OK &&
           scene_init(&pad->scene) == SCENE_OK &&
           scene_add(&pad->scene, &node, NN_NONE) == SCENE_OK &&
           physics_init(&pad->physics, &pad->scene) == PHYSICS_OK &&
           control_init(&pad->control, cfg) == CONTROL_OK &&
           control_attach(&pad->control, node, NN_NONE, CONTROL_DRIVE_KINEMATIC) == CONTROL_OK;
}

bool pad_frame(pad_t *pad, float elapsed_s)
{
    if (control_look_frame(&pad->control, elapsed_s, &pad->angles) != CONTROL_OK)
        return false;
    scene_update(&pad->scene);
    if (control_drive(&pad->control, elapsed_s) != CONTROL_OK)
        return false;
    scene_update(&pad->scene);
    if (input_is_pressed(&pad->input, PAD_SOUTH))
        pad->presses++;
    return scene_position(&pad->scene, &pad->position, pad->control.node.slot) == SCENE_OK;
}
