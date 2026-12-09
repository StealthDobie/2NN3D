/* control.c: maps actions onto one scene node, either a body or a free pose. */

#include <assert.h>

#include "control.h"
#include "id.h"

static const float CONTROL_ACCEL_MPS2 = 28.0f;
static const float CONTROL_JUMP_MPS = 6.5f;
static const float CONTROL_YAW_PER_PX = 0.003f;
static const float CONTROL_PITCH_PER_PX = 0.003f;
static const float CONTROL_PITCH_LIMIT = 1.2f;
static const float CONTROL_FLY_MPS = 8.0f;
static const float CONTROL_DIR_MIN = 0.000001f;

/* Propagates any non-OK status. Permitted only in functions that acquire nothing. */
#define CONTROL_TRY(expr)                         \
    do {                                          \
        control_status_t control_try_s_ = (expr); \
        if (control_try_s_ != CONTROL_OK)         \
            return control_try_s_;                \
    } while (0)

/* Maps a scene failure onto CONTROL_ERR_SCENE. */
static control_status_t control_from_scene(scene_status_t status);

/* Maps a physics failure onto CONTROL_ERR_PHYSICS. */
static control_status_t control_from_physics(physics_status_t status);

/* Turns a physics body from the mouse x axis. */
static control_status_t control_turn_body(control_t *control);

/* Turns a free node from both mouse axes. */
static control_status_t control_turn_free(control_t *control);

/* Writes planar acceleration and an optional jump. */
static control_status_t control_drive_body(control_t *control);

/* Moves a free node along its full forward. */
static control_status_t control_drive_free(control_t *control, float dt_s);

/* Unit direction, or zero when the vector is degenerate. */
static vec3_t control_unit(vec3_t v);

/* Clamps a wish vector to length 1. */
static vec3_t control_limit(vec3_t wish);

static control_status_t control_from_scene(scene_status_t status)
{
    if (status != SCENE_OK)
        return CONTROL_ERR_SCENE;
    return CONTROL_OK;
}

static control_status_t control_from_physics(physics_status_t status)
{
    if (status != PHYSICS_OK)
        return CONTROL_ERR_PHYSICS;
    return CONTROL_OK;
}

static vec3_t control_unit(vec3_t v)
{
    if (vec_length(v) <= CONTROL_DIR_MIN)
        return vec_zero();
    return vec_normalize(v);
}

static vec3_t control_limit(vec3_t wish)
{
    if (vec_length(wish) > 1.0f)
        return vec_normalize(wish);
    return wish;
}

static control_status_t control_turn_body(control_t *control)
{
    vec3_t euler = vec_zero();
    float look_x = input_axis(control->input, INPUT_ACTION_LOOK_X);

    CONTROL_TRY(control_from_scene(scene_euler(control->scene, &euler, control->node)));
    euler.y -= look_x * CONTROL_YAW_PER_PX;
    return control_from_scene(scene_set_euler(control->scene, control->node, euler));
}

static control_status_t control_turn_free(control_t *control)
{
    vec3_t euler = vec_zero();
    float look_x = input_axis(control->input, INPUT_ACTION_LOOK_X);
    float look_y = input_axis(control->input, INPUT_ACTION_LOOK_Y);

    CONTROL_TRY(control_from_scene(scene_euler(control->scene, &euler, control->node)));
    euler.y -= look_x * CONTROL_YAW_PER_PX;
    euler.x -= look_y * CONTROL_PITCH_PER_PX;
    euler.x = vec_clampf(euler.x, -CONTROL_PITCH_LIMIT, CONTROL_PITCH_LIMIT);
    return control_from_scene(scene_set_euler(control->scene, control->node, euler));
}

static control_status_t control_drive_body(control_t *control)
{
    vec3_t forward = vec_zero();
    vec3_t wish = vec_zero();
    vec3_t velocity = vec_zero();
    bool grounded = false;

    CONTROL_TRY(control_from_scene(
        scene_planar_forward(control->scene, &forward, control->node)));
    wish = control_wish_dir(forward,
                            input_axis(control->input, INPUT_ACTION_FORWARD),
                            input_axis(control->input, INPUT_ACTION_STRAFE));
    CONTROL_TRY(control_from_physics(
        physics_set_accel(control->physics, control->body, vec_scale(wish, CONTROL_ACCEL_MPS2))));
    if (!input_pressed(control->input, INPUT_ACTION_JUMP))
        return CONTROL_OK;
    CONTROL_TRY(control_from_physics(physics_grounded(control->physics, &grounded, control->body)));
    if (!grounded)
        return CONTROL_OK;
    CONTROL_TRY(control_from_physics(physics_velocity(control->physics, &velocity, control->body)));
    velocity.y = CONTROL_JUMP_MPS;
    return control_from_physics(physics_set_velocity(control->physics, control->body, velocity));
}

static control_status_t control_drive_free(control_t *control, float dt_s)
{
    mat4_t world = mat_identity();
    vec3_t position = vec_zero();
    vec3_t wish = vec_zero();

    CONTROL_TRY(control_from_scene(scene_world(control->scene, &world, control->node)));
    CONTROL_TRY(control_from_scene(scene_position(control->scene, &position, control->node)));
    wish = control_fly_dir(mat_forward(world),
                           input_axis(control->input, INPUT_ACTION_FORWARD),
                           input_axis(control->input, INPUT_ACTION_STRAFE),
                           input_axis(control->input, INPUT_ACTION_RISE));
    position = vec_add(position, vec_scale(wish, CONTROL_FLY_MPS * dt_s));
    return control_from_scene(scene_set_position(control->scene, control->node, position));
}

vec3_t control_wish_dir(vec3_t planar_forward, float forward, float strafe)
{
    vec3_t fwd = control_unit(vec_make(planar_forward.x, 0.0f, planar_forward.z));
    vec3_t right = control_unit(vec_cross(fwd, vec_up()));
    vec3_t wish = vec_add(vec_scale(fwd, forward), vec_scale(right, strafe));

    return control_limit(wish);
}

vec3_t control_fly_dir(vec3_t forward, float forward_axis, float strafe, float rise)
{
    vec3_t fwd = control_unit(forward);
    vec3_t right = control_unit(vec_cross(fwd, vec_up()));
    vec3_t wish = vec_add(vec_scale(fwd, forward_axis), vec_scale(right, strafe));

    wish = vec_add(wish, vec_scale(vec_up(), rise));
    return control_limit(wish);
}

control_status_t control_init(control_t *control, scene_t *scene,
                              physics_world_t *physics, input_t *input)
{
    if (control == NULL || scene == NULL || physics == NULL || input == NULL)
        return CONTROL_ERR_ARG;
    control->scene = scene;
    control->physics = physics;
    control->input = input;
    control->node = NN_NONE;
    control->body = NN_NONE;
    control->drive = CONTROL_DRIVE_PHYSICS;
    return CONTROL_OK;
}

control_status_t control_attach(control_t *control, size_t node, size_t body,
                                control_drive_t drive)
{
    if (control == NULL)
        return CONTROL_ERR_ARG;
    if (nn_is_none(node))
        return CONTROL_ERR_ARG;
    if (drive == CONTROL_DRIVE_PHYSICS && nn_is_none(body))
        return CONTROL_ERR_ARG;
    assert(drive == CONTROL_DRIVE_PHYSICS || drive == CONTROL_DRIVE_KINEMATIC);
    control->node = node;
    control->body = body;
    control->drive = drive;
    return CONTROL_OK;
}

control_status_t control_turn(control_t *control)
{
    if (control == NULL || control->scene == NULL || control->input == NULL)
        return CONTROL_ERR_ARG;
    if (nn_is_none(control->node))
        return CONTROL_ERR_ARG;
    if (control->drive == CONTROL_DRIVE_KINEMATIC)
        return control_turn_free(control);
    return control_turn_body(control);
}

control_status_t control_drive(control_t *control, float dt_s)
{
    if (control == NULL || control->scene == NULL || control->input == NULL)
        return CONTROL_ERR_ARG;
    if (dt_s < 0.0f)
        return CONTROL_ERR_ARG;
    if (nn_is_none(control->node))
        return CONTROL_ERR_ARG;
    if (control->drive == CONTROL_DRIVE_KINEMATIC)
        return control_drive_free(control, dt_s);
    if (control->physics == NULL || nn_is_none(control->body))
        return CONTROL_ERR_ARG;
    return control_drive_body(control);
}
