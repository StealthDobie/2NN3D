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
static vec3_t control_look_delta(const control_t *control);

/* Adds delta to euler with the pitch held inside the tuning limit. */
static vec3_t control_apply_look(const control_t *control, vec3_t euler, vec3_t delta);

/* Apply this tick's target speed, leaving vertical flight to the integrator. */
static void control_walk(physics_body_t *body, const control_tuning_t *t, vec3_t wish,
                         float dt_s);

/* Spend a press at most once and select gravity for the current flight phase. */
static void control_jump_body(control_t *control, physics_body_t *body);

/* Orthogonal projection onto the plane with the supplied unit normal. */
static vec3_t control_tangent(vec3_t v, vec3_t normal);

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
    control->jump_buffer.remaining = 0;
    control->coyote_left = 0;
    control->rising = false;
    return CONTROL_OK;
}

control_status_t control_look(control_t *control)
{
    return control_look_capture(control, NULL);
}

control_status_t control_look_capture(control_t *control, vec3_t *inout_euler_rad)
{
    CONTROL_TRY(control_validate_attached(control));

    scene_t *scene = control->cfg.scene;
    vec3_t euler = vec_zero();
    CONTROL_TRY(control_from_scene(scene_euler(scene, &euler, control->node.slot)));
    vec3_t delta = control_look_delta(control);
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
    if (!isfinite(dt_s) || dt_s < 0.0f)
        return CONTROL_ERR_ARG;
    if (control->drive == CONTROL_DRIVE_KINEMATIC)
        return control_drive_free(control, dt_s);

    const control_cfg_t *cfg = &control->cfg;
    const control_tuning_t *t = &cfg->tuning;
    vec3_t forward;
    CONTROL_TRY(control_from_scene(
        scene_planar_forward(cfg->scene, &forward, control->node.slot)));
    vec3_t wish = control_wish_dir(forward, input_axis(cfg->input, cfg->actions.forward),
                                   input_axis(cfg->input, cfg->actions.strafe));
    physics_body_t *body = &cfg->physics->bodies[control->body.slot];
    /* A launch can follow the previous step's contact. A tangent ascent is still walking. */
    bool follow = body->on_ground;
    if (follow && body->velocity_mps.y > 0 &&
        (t->snap_m > 0 || t->step_height_m > 0 || t->slope_limit_rad > 0)) {
        vec3_t n = body->ground_normal.y > 0 ? body->ground_normal : vec_up();
        float tolerance = CONTROL_DIR_MIN * fmaxf(1, vec_length(body->velocity_mps));
        follow = vec_dot(body->velocity_mps, n) <= tolerance;
    }
    body->motion = (physics_motion_t){
        .own_friction = t->max_speed_mps > 0,
        .snap_m = t->snap_m,
        .step_height_m = t->step_height_m,
        .follow_ground = follow,
        .walkable_y = t->slope_limit_rad > 0 ? fmaxf(cosf(t->slope_limit_rad), CONTROL_DIR_MIN)
                                              : 0
    };
    if (body->motion.own_friction || body->motion.walkable_y > 0)
        control_walk(body, t, wish, dt_s);
    else
        body->accel_mps2 = vec_scale(wish, t->accel_mps2);
    control_jump_body(control, body);
    return CONTROL_OK;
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

static vec3_t control_look_delta(const control_t *control)
{
    const input_t *input = control->cfg.input;
    control_tuning_t tuning = control->cfg.tuning;
    float yaw = -input_axis(input, control->cfg.actions.look_x) * tuning.yaw_per_px;
    float pitch = -input_axis(input, control->cfg.actions.look_y) * tuning.pitch_per_px;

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

bool control_buffer_step(control_buffer_t *buffer, bool pressed, unsigned steps)
{
    if (!buffer || (!pressed && !buffer->remaining))
        return false;
    buffer->remaining = pressed ? steps : buffer->remaining - 1;
    return true;
}

static vec3_t control_tangent(vec3_t v, vec3_t normal)
{
    return vec_sub(v, vec_scale(normal, vec_dot(v, normal)));
}

static void control_walk(physics_body_t *body, const control_tuning_t *t, vec3_t wish,
                         float dt_s)
{
    bool air = !body->motion.follow_ground;
    vec3_t normal = body->ground_normal;
    bool slope = body->motion.walkable_y > 0 && normal.y > 0;
    vec3_t v = body->velocity_mps;
    float magnitude = vec_length(wish);
    if (slope && !air) {
        wish = vec_scale(control_unit(control_tangent(wish, normal)), magnitude);
        v = control_tangent(v, normal);
    } else {
        v.y = 0;
        if (slope && normal.y < body->motion.walkable_y) {
            vec3_t downhill = control_unit(vec_make(normal.x, 0, normal.z));
            if (vec_dot(wish, downhill) < 0)
                wish = control_tangent(wish, downhill);
            if (vec_dot(v, downhill) < 0)
                v = control_tangent(v, downhill);
        }
    }
    float cap = air && t->air_max_speed_mps > 0 ? t->air_max_speed_mps : t->max_speed_mps;
    float accel = air && body->motion.own_friction ? t->air_accel_mps2 : t->accel_mps2;
    float speed = vec_length(v);
    magnitude = vec_length(wish);
    if (cap > 0 && speed > 0 && (magnitude == 0 || speed > cap)) {
        float stop = air ? t->air_stop_speed_mps : t->stop_speed_mps;
        float friction = air ? t->air_friction : t->friction;
        float drop = friction * fmaxf(speed, stop) * dt_s;
        v = vec_scale(v, fmaxf(0, speed - drop) / speed);
        speed = vec_length(v);
    }
    if (magnitude > CONTROL_DIR_MIN) {
        vec3_t dir = vec_scale(wish, 1 / magnitude);
        float delta = accel * dt_s;
        if (cap > 0)
            delta = fminf(delta, fmaxf(0, cap * magnitude - vec_dot(v, dir)));
        else
            delta *= magnitude;
        v = vec_add(v, vec_scale(dir, delta));
        /* Do not turn an external impulse into an instant stop. */
        float limit = fmaxf(cap, speed);
        if (cap > 0 && vec_length(v) > limit)
            v = vec_scale(control_unit(v), limit);
    }
    if (air || !slope)
        v.y = body->velocity_mps.y;
    if (magnitude > CONTROL_DIR_MIN && accel > 0)
        body->motion.own_friction = true;
    body->velocity_mps = v;
    body->accel_mps2 = vec_zero();
}

static void control_jump_body(control_t *control, physics_body_t *body)
{
    const control_tuning_t *t = &control->cfg.tuning;
    if (body->landing_jump) {
        control->jump_buffer.remaining = 0;
        control->coyote_left = 0;
        control->rising = true;
    }
    if (body->on_ground) {
        control->coyote_left = t->coyote_steps;
        control->rising = false;
    }
    bool pending = control_buffer_step(&control->jump_buffer, control->jump_latched,
                                       t->jump_buffer_steps);
    control->jump_latched = false;
    if (pending && (body->on_ground || control->coyote_left)) {
        control->jump_buffer.remaining = 0;
        control->coyote_left = 0;
        control->rising = true;
        body->motion.follow_ground = false;
        body->velocity_mps.y = t->jump_mps;
    } else {
        if (!body->on_ground && control->coyote_left)
            --control->coyote_left;
        if (pending && t->jump_buffer_steps)
            body->motion.landing_mps = t->jump_mps;
    }

    bool held = input_axis(control->cfg.input, control->cfg.actions.jump) > 0;
    if (body->velocity_mps.y <= 0)
        control->rising = false;
    if (control->rising && !held && t->jump_cut > 0 && t->jump_cut < 1) {
        body->velocity_mps.y *= t->jump_cut;
        control->rising = false;
    }
    float vy = body->velocity_mps.y;
    float scale = vy > 0 ? t->rise_gravity : t->fall_gravity;
    if (held && fabsf(vy) < t->apex_speed_mps && t->apex_gravity > 0)
        scale = t->apex_gravity;
    body->motion.gravity_scale = scale;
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
