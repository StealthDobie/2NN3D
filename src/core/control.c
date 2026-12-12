/* control.c: maps actions onto one scene node, either a body or a free pose. */

#include <assert.h>
#include <math.h>

#include "nn3d/control.h"
#include "nn3d/id.h"

static const float CONTROL_DIR_MIN = 0.000001f;

/* Propagates any non-OK status. Permitted only in functions that acquire nothing. */
#define CONTROL_TRY(expr)                         \
    do {                                          \
        control_status_t control_try_s_ = (expr); \
        if (control_try_s_ != CONTROL_OK)         \
            return control_try_s_;                \
    } while (0)

/* Rejects a NULL or unattached controller. Fails with CONTROL_ERR_ARG. */
static control_status_t control_validate_attached(const control_t *control);

/* Maps a scene failure onto CONTROL_ERR_SCENE. */
static control_status_t control_from_scene(scene_status_t status);

/* Maps a physics failure onto CONTROL_ERR_PHYSICS. */
static control_status_t control_from_physics(physics_status_t status);

/* Euler change from this frame's look axes. Pitch is zero for a body. */
static vec3_t control_look_delta(const control_t *control, float frame_s);

/* Adds delta to euler with the pitch held inside the tuning limit. */
static vec3_t control_apply_look(const control_t *control, vec3_t euler, vec3_t delta);

/* Writes planar acceleration from the move axes onto the body. */
static control_status_t control_push_body(control_t *control);

/* Spends a latched jump. Lifts the body only while it is grounded. */
static control_status_t control_jump_body(control_t *control);

/* Moves a free node along its full forward for dt_s seconds. */
static control_status_t control_drive_free(control_t *control, float dt_s);

/* Unit direction, or zero when the vector is degenerate. */
static vec3_t control_unit(vec3_t v);

/* Clamps a wish vector to length 1. */
static vec3_t control_limit(vec3_t wish);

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
    vec3_t planar = vec_add(vec_scale(fwd, forward_axis), vec_scale(right, strafe));

    return control_limit(vec_add(planar, vec_scale(vec_up(), rise)));
}

control_status_t control_init(control_t *control, control_cfg_t cfg)
{
    if (control == NULL)
        return CONTROL_ERR_ARG;
    if (cfg.scene == NULL || cfg.physics == NULL || cfg.input == NULL)
        return CONTROL_ERR_ARG;

    *control = (control_t){
        .cfg = cfg,
        .node = NN_REF_NONE,
        .body = NN_REF_NONE,
        .drive = CONTROL_DRIVE_PHYSICS,
        .jump_latched = false
    };
    return CONTROL_OK;
}

control_status_t control_attach(control_t *control, size_t node, size_t body,
                                control_drive_t drive)
{
    if (control == NULL || nn_is_none(node))
        return CONTROL_ERR_ARG;
    if (drive == CONTROL_DRIVE_PHYSICS && nn_is_none(body))
        return CONTROL_ERR_ARG;

    nn_ref_t node_ref = {0};
    CONTROL_TRY(control_from_scene(scene_capture_ref(control->cfg.scene, &node_ref, node)));
    nn_ref_t body_ref = NN_REF_NONE;
    if (drive == CONTROL_DRIVE_PHYSICS)
        CONTROL_TRY(control_from_physics(
            physics_capture_ref(control->cfg.physics, &body_ref, body)));
    control->node = node_ref;
    control->body = body_ref;
    control->drive = drive;
    control->jump_latched = false;
    return CONTROL_OK;
}

control_status_t control_look(control_t *control)
{
    return control_look_capture(control, NULL);
}

control_status_t control_look_capture(control_t *control, vec3_t *inout_euler_rad)
{
    return control_look_frame(control, 0.0f, inout_euler_rad);
}

control_status_t control_look_frame(control_t *control, float frame_s, vec3_t *inout_euler_rad)
{
    if (!isfinite(frame_s) || frame_s < 0.0f)
        return CONTROL_ERR_ARG;
    CONTROL_TRY(control_validate_attached(control));

    scene_t *scene = control->cfg.scene;
    vec3_t euler = vec_zero();
    CONTROL_TRY(control_from_scene(scene_euler(scene, &euler, control->node.slot)));
    vec3_t delta = control_look_delta(control, frame_s);
    if (!isfinite(delta.x) || !isfinite(delta.y))
        return CONTROL_ERR_ARG;
    if (delta.x == 0 && delta.y == 0)
        return CONTROL_OK;
    euler = control_apply_look(control, euler, delta);
    CONTROL_TRY(control_from_scene(scene_set_euler_immediate(scene, control->node.slot, euler)));
    if (inout_euler_rad != NULL)
        *inout_euler_rad = euler;
    return CONTROL_OK;
}

control_status_t control_latch(control_t *control)
{
    if (control == NULL)
        return CONTROL_ERR_ARG;
    if (input_is_pressed(control->cfg.input, control->cfg.actions.jump))
        control->jump_latched = true;
    return CONTROL_OK;
}

control_status_t control_drive(control_t *control, float dt_s)
{
    CONTROL_TRY(control_validate_attached(control));
    if (dt_s < 0.0f)
        return CONTROL_ERR_ARG;
    if (control->drive == CONTROL_DRIVE_KINEMATIC)
        return control_drive_free(control, dt_s);

    CONTROL_TRY(control_push_body(control));
    return control_jump_body(control);
}

static control_status_t control_validate_attached(const control_t *control)
{
    if (control == NULL || nn_ref_is_none(control->node))
        return CONTROL_ERR_ARG;
    size_t slot = NN_NONE;
    CONTROL_TRY(control_from_scene(scene_resolve_ref(control->cfg.scene, &slot, control->node)));
    if (control->drive == CONTROL_DRIVE_PHYSICS)
        return control_from_physics(
            physics_resolve_ref(control->cfg.physics, &slot, control->body));
    return CONTROL_OK;
}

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

static vec3_t control_look_delta(const control_t *control, float frame_s)
{
    const input_t *input = control->cfg.input;
    control_tuning_t tuning = control->cfg.tuning;
    float yaw = -input_look_delta(input, control->cfg.actions.look_x, tuning.yaw_per_px,
                                  control->cfg.pad_look.yaw_rad_s * frame_s);
    float pitch = -input_look_delta(input, control->cfg.actions.look_y, tuning.pitch_per_px,
                                    control->cfg.pad_look.pitch_rad_s * frame_s);

    if (control->drive == CONTROL_DRIVE_PHYSICS)
        pitch = 0.0f;
    return vec_make(pitch, yaw, 0.0f);
}

static vec3_t control_apply_look(const control_t *control, vec3_t euler, vec3_t delta)
{
    float limit = control->cfg.tuning.pitch_limit_rad;
    vec3_t turned = vec_add(euler, delta);

    assert(limit >= 0.0f);
    if (control->drive == CONTROL_DRIVE_KINEMATIC)
        turned.x = vec_clampf(turned.x, -limit, limit);
    return turned;
}

static control_status_t control_push_body(control_t *control)
{
    const input_t *input = control->cfg.input;
    vec3_t forward = vec_zero();

    assert(!nn_ref_is_none(control->body));
    CONTROL_TRY(control_from_scene(
        scene_planar_forward(control->cfg.scene, &forward, control->node.slot)));

    vec3_t wish = control_wish_dir(forward,
                                   input_axis(input, control->cfg.actions.forward),
                                   input_axis(input, control->cfg.actions.strafe));
    vec3_t accel = vec_scale(wish, control->cfg.tuning.accel_mps2);
    return control_from_physics(physics_set_accel(control->cfg.physics, control->body.slot, accel));
}

static control_status_t control_jump_body(control_t *control)
{
    physics_world_t *physics = control->cfg.physics;
    bool grounded = false;
    vec3_t velocity = vec_zero();

    if (!control->jump_latched)
        return CONTROL_OK;
    control->jump_latched = false;
    CONTROL_TRY(control_from_physics(physics_grounded(physics, &grounded, control->body.slot)));
    if (!grounded)
        return CONTROL_OK;

    CONTROL_TRY(control_from_physics(physics_velocity(physics, &velocity, control->body.slot)));
    velocity.y = control->cfg.tuning.jump_mps;
    return control_from_physics(physics_set_velocity(physics, control->body.slot, velocity));
}

static control_status_t control_drive_free(control_t *control, float dt_s)
{
    scene_t *scene = control->cfg.scene;
    const input_t *input = control->cfg.input;
    mat4_t world = mat_identity();
    vec3_t position = vec_zero();

    assert(dt_s >= 0.0f);
    CONTROL_TRY(control_from_scene(scene_world(scene, &world, control->node.slot)));
    CONTROL_TRY(control_from_scene(scene_position(scene, &position, control->node.slot)));

    vec3_t wish = control_fly_dir(mat_forward(world),
                                  input_axis(input, control->cfg.actions.forward),
                                  input_axis(input, control->cfg.actions.strafe),
                                  input_axis(input, control->cfg.actions.rise));
    float reach_m = control->cfg.tuning.fly_mps * dt_s;
    position = vec_add(position, vec_scale(wish, reach_m));
    return control_from_scene(scene_set_position(scene, control->node.slot, position));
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
