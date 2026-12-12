/* control.c: maps actions onto one scene node, either a body or a free pose. */

#include <assert.h>
#include <math.h>
#include <string.h>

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

/* Ground and air use the same speed model with different rates and caps. */
typedef struct {
    float cap_mps;
    float accel_mps2;
    float stop_mps;
    float friction;
} control_pace_t;

/* Require a live, dynamic, non-trigger body bound to the active TRS root. */
static bool control_has_dynamic_root(const control_t *control);

/* Check the checkpoint against both current lifetimes. */
static bool control_is_compatible(const control_t *control, const control_state_t *state);

/* Reject any nonfinite component before publishing a display correction. */
static bool control_is_finite(vec3_t value);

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

/* Build one step of support and friction requests from the previous contact. */
static physics_motion_t control_motion(const physics_body_t *body, const control_tuning_t *t);

/* A launch leaves support. An uphill velocity tangent to the ground keeps following it. */
static bool control_is_following(const physics_body_t *body, const control_tuning_t *t);

/* Apply the speed model in the contact plane, preserving vertical flight in air. */
static void control_walk(physics_body_t *body, const control_tuning_t *t, vec3_t wish,
                         float dt_s);

/* Select the speed cap and rates for the current medium. */
static control_pace_t control_pace(const physics_body_t *body, const control_tuning_t *t);

/* Remove only the uphill component on a steep face. */
static vec3_t control_restrict_uphill(vec3_t v, vec3_t downhill);

/* Coast or decay excess momentum, then accelerate along the wish direction. */
static vec3_t control_steer(vec3_t velocity, vec3_t wish, control_pace_t pace, float dt_s);

/* Record a launch from support or a buffered landing, consuming both jump windows. */
static void control_spend_jump(control_t *control);

/* Resolve this step's press and request a landing impulse if still in flight. */
static control_status_t control_jump_body(control_t *control, physics_body_t *body);

/* Cut a released jump once and select gravity for the resulting flight phase. */
static void control_shape_jump(control_t *control, physics_body_t *body);

/* Orthogonal projection onto the plane with the supplied unit normal. */
static vec3_t control_tangent(vec3_t v, vec3_t normal);

/* Moves a free node along its full forward for dt_s seconds. */
static control_status_t control_drive_free(control_t *control, float dt_s);

/* Unit direction, or zero when the vector is degenerate. */
static vec3_t control_unit(vec3_t v);

/* Clamps a wish vector to length 1. */
static vec3_t control_limit(vec3_t wish);

control_status_t control_buffer_step(control_buffer_t *buffer, bool *pending, bool pressed,
                                     size_t steps)
{
    if (!buffer || !pending)
        return CONTROL_ERR_ARG;
    *pending = pressed || buffer->remaining > 0;
    if (pressed)
        buffer->remaining = steps;
    else if (*pending)
        --buffer->remaining;
    return CONTROL_OK;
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
    vec3_t forward = vec_zero();
    CONTROL_TRY(control_from_scene(
        scene_planar_forward(cfg->scene, &forward, control->node.slot)));
    vec3_t wish = control_wish_dir(forward, input_axis(cfg->input, cfg->actions.forward),
                                   input_axis(cfg->input, cfg->actions.strafe));
    physics_world_t *world = cfg->physics;
    physics_body_t *body = &world->bodies[control->body.slot];
    body->motion = control_motion(body, t);
    if (body->motion.own_friction || body->motion.walkable_y > 0)
        control_walk(body, t, wish, dt_s);
    else
        body->accel_mps2 = vec_scale(wish, t->accel_mps2);
    return control_jump_body(control, body);
}

control_status_t control_save(const control_t *control, control_state_t *out)
{
    if (!out || !control_has_dynamic_root(control))
        return CONTROL_ERR_ARG;
    const scene_t *scene = control->cfg.scene;
    const physics_world_t *world = control->cfg.physics;
    const scene_node_t *root = &scene->nodes[control->node.slot];
    out->ref = control->body;
    out->position = root->position;
    out->rotation = root->rotation;
    out->scale = root->scale;
    out->body = world->bodies[control->body.slot];
    memcpy(out->runtime, (const unsigned char *)control + offsetof(control_t, jump_latched),
           sizeof(out->runtime));
    return CONTROL_OK;
}

control_status_t control_restore(control_t *control, const control_state_t *state)
{
    if (!control_is_compatible(control, state))
        return CONTROL_ERR_ARG;
    scene_t *scene = control->cfg.scene;
    size_t node = control->node.slot;
    scene_node_t *root = &scene->nodes[node];
    root->position = state->position;
    root->rotation = state->rotation;
    root->scale = state->scale;
    root->previous.valid = false;
    /* A pending trigger handoff belongs to the live world. Restoring an old
     * pair row can erase an overlap or revive a peer removed since capture. */
    physics_world_t *world = control->cfg.physics;
    physics_body_t *live = &world->bodies[state->ref.slot];
    physics_body_t restored = state->body;
    restored.was_trigger = live->was_trigger;
    memcpy(restored.pairs, live->pairs, sizeof(restored.pairs));
    *live = restored;
    memcpy((unsigned char *)control + offsetof(control_t, jump_latched), state->runtime,
           sizeof(state->runtime));
    scene_update(scene);
    return CONTROL_OK;
}

control_status_t control_correct(ease_spring_vec_t *error, vec3_t drawn, vec3_t simulated,
                                 float snap_m)
{
    if (!error || !isfinite(snap_m) || snap_m < 0)
        return CONTROL_ERR_ARG;
    /* Compare before narrowing. Even finite positions can overflow a float
     * subtraction, and squaring very small offsets can underflow to zero. */
    double x = (double)drawn.x - simulated.x;
    double y = (double)drawn.y - simulated.y;
    double z = (double)drawn.z - simulated.z;
    double squared = x * x + y * y + z * z;
    if (!isfinite(squared))
        return CONTROL_ERR_ARG;
    bool snap = squared > (double)snap_m * snap_m;
    *error = (ease_spring_vec_t){.value = snap ? vec_zero() : vec_sub(drawn, simulated)};
    return CONTROL_OK;
}

control_status_t control_present(const control_t *control, scene_t *display,
                                 ease_spring_vec_t *error, control_frame_t frame)
{
    if (!control_has_dynamic_root(control) || !display || !error || display == control->cfg.scene ||
        !isfinite(frame.frequency_hz) || frame.frequency_hz <= 0 ||
        !isfinite(frame.dt_s) || frame.dt_s < 0)
        return CONTROL_ERR_ARG;
    size_t node = NN_NONE;
    if (scene_resolve_ref(display, &node, control->node) != SCENE_OK)
        return CONTROL_ERR_SCENE;
    if (display->nodes[node].parent != NN_NONE)
        return CONTROL_ERR_SCENE;
    const ease_spring_tuning_t tuning = {
        .frequency_hz = frame.frequency_hz, .damping_ratio = 1
    };
    ease_spring_vec_t next = ease_spring_vec(*error, vec_zero(), tuning, frame.dt_s);
    vec3_t drawn = vec_add(frame.position, next.value);
    if (!control_is_finite(drawn) || !control_is_finite(next.velocity))
        return CONTROL_ERR_ARG;
    /* The display can carry a manual basis even when the simulation root uses TRS. */
    const scene_node_t *root = &display->nodes[node];
    scene_status_t status = root->pose == SCENE_POSE_MANUAL
        ? scene_set_local(display, node, mat_replace_translation(root->local, drawn))
        : scene_set_position_immediate(display, node, drawn);
    if (status != SCENE_OK)
        return CONTROL_ERR_SCENE;
    scene_update(display);
    *error = next;
    return CONTROL_OK;
}

static bool control_has_dynamic_root(const control_t *control)
{
    if (!control || control->drive != CONTROL_DRIVE_PHYSICS)
        return false;
    const scene_t *scene = control->cfg.scene;
    const physics_world_t *world = control->cfg.physics;
    if (!world || !scene || world->scene != scene)
        return false;
    size_t node = NN_NONE;
    size_t index = NN_NONE;
    if (scene_resolve_ref(scene, &node, control->node) != SCENE_OK ||
        physics_resolve_ref(world, &index, control->body) != PHYSICS_OK)
        return false;
    const scene_node_t *root = &scene->nodes[node];
    const physics_body_t *body = &world->bodies[index];
    return body->inverse_mass > 0 && root->parent == NN_NONE && root->pose == SCENE_POSE_TRS &&
           !body->trigger && body->node.slot == node &&
           body->node.generation == control->node.generation;
}

static bool control_is_compatible(const control_t *control, const control_state_t *state)
{
    if (!state || !control_has_dynamic_root(control))
        return false;
    if (state->ref.slot != control->body.slot || state->ref.generation != control->body.generation)
        return false;
    const physics_body_t *saved = &state->body;
    return saved->occupied && !saved->trigger && saved->inverse_mass > 0 &&
           saved->generation == control->body.generation &&
           saved->node.slot == control->node.slot &&
           saved->node.generation == control->node.generation;
}

static bool control_is_finite(vec3_t value)
{
    return isfinite(value.x) && isfinite(value.y) && isfinite(value.z);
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

static physics_motion_t control_motion(const physics_body_t *body, const control_tuning_t *t)
{
    assert(body && t);
    return (physics_motion_t){
        .own_friction = t->max_speed_mps > 0,
        .snap_m = t->snap_m,
        .step_height_m = t->step_height_m,
        .follow_ground = control_is_following(body, t),
        .walkable_y = t->slope_limit_rad > 0 ? fmaxf(cosf(t->slope_limit_rad), CONTROL_DIR_MIN)
                                              : 0
    };
}

static bool control_is_following(const physics_body_t *body, const control_tuning_t *t)
{
    assert(body && t);
    if (!body->on_ground || body->velocity_mps.y <= 0)
        return body->on_ground;
    if (t->snap_m <= 0 && t->step_height_m <= 0 && t->slope_limit_rad <= 0)
        return true;
    vec3_t normal = body->ground_normal.y > 0 ? body->ground_normal : vec_up();
    float tolerance = CONTROL_DIR_MIN * fmaxf(1, vec_length(body->velocity_mps));
    return vec_dot(body->velocity_mps, normal) <= tolerance;
}

static void control_walk(physics_body_t *body, const control_tuning_t *t, vec3_t wish,
                         float dt_s)
{
    assert(body && t && dt_s >= 0);
    vec3_t normal = body->ground_normal;
    bool slope = body->motion.walkable_y > 0 && normal.y > 0;
    bool tangent = slope && body->motion.follow_ground;
    vec3_t velocity = body->velocity_mps;
    if (tangent) {
        float magnitude = vec_length(wish);
        wish = vec_scale(control_unit(control_tangent(wish, normal)), magnitude);
        velocity = control_tangent(velocity, normal);
    } else {
        velocity.y = 0;
    }
    if (!tangent && slope && normal.y < body->motion.walkable_y) {
        vec3_t downhill = control_unit(vec_make(normal.x, 0, normal.z));
        wish = control_restrict_uphill(wish, downhill);
        velocity = control_restrict_uphill(velocity, downhill);
    }

    control_pace_t pace = control_pace(body, t);
    velocity = control_steer(velocity, wish, pace, dt_s);
    if (!tangent)
        velocity.y = body->velocity_mps.y;
    if (vec_length(wish) > CONTROL_DIR_MIN && pace.accel_mps2 > 0)
        body->motion.own_friction = true;
    body->velocity_mps = velocity;
    body->accel_mps2 = vec_zero();
}

static control_pace_t control_pace(const physics_body_t *body, const control_tuning_t *t)
{
    assert(body && t);
    if (body->motion.follow_ground) {
        return (control_pace_t){
            .cap_mps = t->max_speed_mps, .accel_mps2 = t->accel_mps2,
            .stop_mps = t->stop_speed_mps, .friction = t->friction
        };
    }
    return (control_pace_t){
        .cap_mps = t->air_max_speed_mps > 0 ? t->air_max_speed_mps : t->max_speed_mps,
        .accel_mps2 = body->motion.own_friction ? t->air_accel_mps2 : t->accel_mps2,
        .stop_mps = t->air_stop_speed_mps, .friction = t->air_friction
    };
}

static vec3_t control_restrict_uphill(vec3_t v, vec3_t downhill)
{
    return vec_dot(v, downhill) < 0 ? control_tangent(v, downhill) : v;
}

static vec3_t control_steer(vec3_t velocity, vec3_t wish, control_pace_t pace, float dt_s)
{
    assert(dt_s >= 0);
    float cap = pace.cap_mps;
    float speed = vec_length(velocity);
    float magnitude = vec_length(wish);
    if (cap > 0 && speed > 0 && (magnitude == 0 || speed > cap)) {
        float drop = pace.friction * fmaxf(speed, pace.stop_mps) * dt_s;
        velocity = vec_scale(velocity, fmaxf(0, speed - drop) / speed);
        speed = vec_length(velocity);
    }
    if (magnitude <= CONTROL_DIR_MIN)
        return velocity;

    vec3_t direction = vec_scale(wish, 1 / magnitude);
    float delta = pace.accel_mps2 * dt_s;
    if (cap > 0)
        delta = fminf(delta, fmaxf(0, cap * magnitude - vec_dot(velocity, direction)));
    else
        delta *= magnitude;
    velocity = vec_add(velocity, vec_scale(direction, delta));
    /* Keep excess speed from an external impulse until friction bleeds it off. */
    float limit = fmaxf(cap, speed);
    if (cap > 0 && vec_length(velocity) > limit)
        velocity = vec_scale(control_unit(velocity), limit);
    return velocity;
}

static void control_spend_jump(control_t *control)
{
    assert(control && control->drive == CONTROL_DRIVE_PHYSICS);
    control->jump_buffer.remaining = 0;
    control->coyote_left = 0;
    control->rising = true;
}

static control_status_t control_jump_body(control_t *control, physics_body_t *body)
{
    assert(control && body && body->occupied);
    const control_tuning_t *t = &control->cfg.tuning;
    if (body->landing_jump)
        control_spend_jump(control);
    if (body->on_ground) {
        control->coyote_left = t->coyote_steps;
        control->rising = false;
    }

    bool pending = false;
    CONTROL_TRY(control_buffer_step(&control->jump_buffer, &pending, control->jump_latched,
                                    t->jump_buffer_steps));
    control->jump_latched = false;
    if (pending && (body->on_ground || control->coyote_left)) {
        control_spend_jump(control);
        body->motion.follow_ground = false;
        body->velocity_mps.y = t->jump_mps;
    } else {
        if (!body->on_ground && control->coyote_left)
            --control->coyote_left;
        if (pending && t->jump_buffer_steps)
            body->motion.landing_mps = t->jump_mps;
    }
    control_shape_jump(control, body);
    return CONTROL_OK;
}

static void control_shape_jump(control_t *control, physics_body_t *body)
{
    assert(control && body);
    const control_tuning_t *t = &control->cfg.tuning;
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

static vec3_t control_tangent(vec3_t v, vec3_t normal)
{
    return vec_sub(v, vec_scale(normal, vec_dot(v, normal)));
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
