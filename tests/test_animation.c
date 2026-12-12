/* test_animation.c: a parent and child, a turning stride and an interrupted transition. */
#include <math.h>
#include <string.h>

#include "nn3d/animation.h"
#include "test.h"

enum {
    ANIM_TEST_JOINTS = 2,
    ANIM_TEST_STEPS = 8,
    ANIM_TICKS_PER_SECOND = 60
};
static const float ANIM_DEG = 0.01745329252f;
static const float ANIM_EPS = 1e-5f;

/* Test clamp, loop, STEP, LINEAR and extraction through wrap. */
static void test_anim_clip(anim_skeleton_t skeleton);

/* Verify rest values, exact and interpolated keys, looping and clamping. */
static void test_anim_keys(const anim_clip_t *clip);

/* Verify root displacement and orientation across whole cycles. */
static void test_anim_motion(const anim_clip_t *clip);

/* Rendering blends the endpoints without changing the fixed clock. */
static void test_anim_interpolate(const anim_clip_t *clip);

/* Check nonuniform scales above and below a rotated joint. */
static void test_anim_scaled_bind(void);

/* Check exact STEP boundaries and signed half turns at common fixed rates. */
static void test_anim_fixed(anim_skeleton_t skeleton);

/* A full loop must hit both STEP keys without losing any signed rotation. */
static void test_anim_rate(const anim_clip_t *clip, anim_pose_t output, size_t hz);

/* Small turns at the end of a clip must survive a large accumulated yaw. */
static void test_anim_tail(anim_skeleton_t skeleton);

/* Check exact endpoints and the shortest arc through zero degrees. */
static void test_anim_blend(anim_local_t a, anim_local_t b);

/* Verify a restart midway through a fade. */
static void test_anim_fade(anim_local_t rest);

/* Verify the final linear fade step lands exactly on the target. */
static void test_anim_finish(anim_local_t a, anim_local_t b);

/* Check normalized influences and a moved palette's conservative radius. */
static void test_anim_vertices(void);

/* Return true when every entry matches the corresponding identity element. */
static bool test_anim_is_identity(mat4_t matrix);

void test_animation_run(void)
{
    anim_joint_t joints[ANIM_TEST_JOINTS] = {0};
    anim_local_t rest = {.scale = {1, 1, 1}, .rotation = quat_identity()};
    joints[0] = (anim_joint_t){.parent = NN_NONE, .rest = rest, .inverse_bind = mat_identity()};
    rest.position.y = 1;
    joints[1] = (anim_joint_t){
        .parent = 1, .rest = rest, .inverse_bind = mat_translate(vec_make(0, -1, 0))
    };
    anim_skeleton_t skeleton = {0};
    test_check(anim_skeleton_init(&skeleton, joints, ANIM_TEST_JOINTS) == ANIM_ERR_ARG,
               "joint must follow parent");
    joints[1].parent = 0;
    if (!test_check(anim_skeleton_init(&skeleton, joints, ANIM_TEST_JOINTS) == ANIM_OK,
                    "skeleton init"))
        return;
    anim_local_t pose[] = {joints[0].rest, joints[1].rest};
    mat4_t model[ANIM_TEST_JOINTS] = {0};
    mat4_t skin[ANIM_TEST_JOINTS] = {0};
    anim_palette_t target = {.model = model, .skin = skin, .capacity = ANIM_TEST_JOINTS};
    target.capacity = 1;
    test_check(anim_build_palette(skeleton, target, pose) == ANIM_ERR_LIMIT, "short palette");
    target.capacity = ANIM_TEST_JOINTS;
    test_check(anim_build_palette(skeleton, target, pose) == ANIM_OK &&
               test_anim_is_identity(skin[0]) && test_anim_is_identity(skin[1]),
               "identity bind pose");
    pose[0].position.x = 2;
    test_check(anim_build_palette(skeleton, target, pose) == ANIM_OK &&
               test_near_vec(mat_translation(model[1]), vec_make(2, 1, 0)), "parent transform");
    test_anim_clip(skeleton);
    test_anim_scaled_bind();
    test_anim_fixed(skeleton);
    test_anim_tail(skeleton);
    test_anim_fade(rest);
    test_anim_vertices();
}

static void test_anim_clip(anim_skeleton_t skeleton)
{
    float times[] = {0, 0.5f, 1};
    anim_value_t move[] = {{.vector = {2, 0, 0}}, {.vector = {4, 1, 1}}, {.vector = {6, 0, 2}}};
    anim_value_t turn[] = {
        {.rotation = quat_identity()},
        {.rotation = quat_from_euler(vec_make(0, 120 * ANIM_DEG, 0))},
        {.rotation = quat_from_euler(vec_make(0, 240 * ANIM_DEG, 0))}
    };
    anim_channel_t channels[] = {
        {.joint = 0, .path = ANIM_TRANSLATION, .interpolation = ANIM_LINEAR,
         .times_s = times, .values = move, .count = 3},
        {.joint = 0, .path = ANIM_ROTATION, .interpolation = ANIM_LINEAR,
         .times_s = times, .values = turn, .count = 3},
        {.joint = 1, .path = ANIM_SCALE, .interpolation = ANIM_STEP,
         .times_s = times, .values = move, .count = 3}
    };
    anim_clip_t clip = {0};
    times[1] = 0;
    test_check(anim_clip_init(&clip, skeleton, channels, 3) == ANIM_ERR_ARG, "bad key times");
    times[1] = 0.5f;
    if (!test_check(anim_clip_init(&clip, skeleton, channels, 3) == ANIM_OK, "valid clip"))
        return;
    test_anim_keys(&clip);
    test_anim_motion(&clip);
    test_anim_interpolate(&clip);
}

static void test_anim_keys(const anim_clip_t *clip)
{
    anim_local_t pose[ANIM_TEST_JOINTS] = {0};
    anim_pose_t output = {.items = pose, .count = ANIM_TEST_JOINTS};
    test_check(anim_sample(clip, output, 0.5, false) == ANIM_OK &&
               pose[0].position.x == 4 && pose[1].scale.x == 4, "exact keys");
    test_check(anim_sample(clip, output, 0.25, true) == ANIM_OK &&
               pose[0].position.x == 3 && pose[1].scale.x == 2 &&
               pose[1].position.y == 1, "linear midpoint, hold and rest");
    test_check(anim_sample(clip, output, 0.125, false) == ANIM_OK &&
               fabsf(quat_euler(pose[0].rotation).y - 30 * ANIM_DEG) < ANIM_EPS,
               "constant angular speed");
    test_check(anim_sample(clip, output, -0.25, true) == ANIM_OK &&
               pose[0].position.x == 5, "negative loop");
    test_check(anim_sample(clip, output, 2, false) == ANIM_OK &&
               pose[0].position.x == 6, "hold last frame");
}

static void test_anim_motion(const anim_clip_t *clip)
{
    anim_local_t pose[ANIM_TEST_JOINTS] = {0};
    anim_pose_t output = {.items = pose, .count = ANIM_TEST_JOINTS};
    anim_player_t player = {.clip = clip, .loop = true};
    anim_motion_t motion = {0};
    anim_motion_t total = {0};
    for (size_t i = 0; i < ANIM_TEST_STEPS; i++) {
        double step = 1.0 / (double)ANIM_TEST_STEPS;
        test_check(anim_step(&player, output, &motion, step) == ANIM_OK &&
                   pose[0].position.x == 0 && pose[0].position.z == 0 &&
                   fabsf(quat_euler(pose[0].rotation).y) < ANIM_EPS, "anchored root");
        total.translation = vec_add(total.translation, motion.translation);
        total.yaw_rad += motion.yaw_rad;
    }
    test_check(player.time_s == 0 && test_near_vec(total.translation, vec_make(4, 0, 2)) &&
               fabsf(total.yaw_rad - 240 * ANIM_DEG) < ANIM_EPS, "loop stride and full yaw");
    test_check(anim_step(&player, output, &motion, 2.5) == ANIM_OK &&
               motion.translation.x == 10 && pose[0].position.y == 1 &&
               fabsf(motion.yaw_rad - 600 * ANIM_DEG) < ANIM_EPS, "multi-wrap and height");
    output.count = 1;
    test_check(anim_step(&player, output, NULL, 1) == ANIM_ERR_LIMIT &&
               player.time_s == 0.5, "short pose preserves clock");
}

static void test_anim_interpolate(const anim_clip_t *clip)
{
    anim_player_t player = {.clip = clip, .loop = true};
    anim_player_t other = player;
    anim_local_t pose[ANIM_TEST_JOINTS] = {0};
    anim_local_t previous[ANIM_TEST_JOINTS] = {0};
    anim_local_t reference[ANIM_TEST_JOINTS] = {0};
    anim_local_t display[ANIM_TEST_JOINTS] = {0};
    anim_pose_t output = {.items = pose, .count = ANIM_TEST_JOINTS};
    anim_pose_t fixed = {.items = reference, .count = ANIM_TEST_JOINTS};
    anim_pose_t frame = {.items = display, .count = ANIM_TEST_JOINTS};
    anim_motion_t expected = {0};
    anim_motion_t motion = {0};
    bool same = anim_step(&player, output, &motion, 0) == ANIM_OK;
    for (size_t tick = 0; tick < ANIM_TICKS_PER_SECOND && same; tick++) {
        double dt = 1.0 / (double)ANIM_TICKS_PER_SECOND;
        memcpy(previous, pose, sizeof(previous));
        anim_status_t a = anim_step(&other, fixed, &expected, dt);
        anim_status_t b = anim_step(&player, output, &motion, dt);
        anim_status_t early = anim_blend(frame, previous, pose, 0.25f);
        anim_status_t late = anim_blend(frame, previous, pose, 0.75f);
        same = a == ANIM_OK && b == ANIM_OK && early == ANIM_OK && late == ANIM_OK &&
               other.time_s == player.time_s && memcmp(reference, pose, sizeof(pose)) == 0 &&
               vec_near(expected.translation, motion.translation, 0) &&
               expected.yaw_rad == motion.yaw_rad;
    }
    test_check(same, "presentation interpolation leaves fixed playback unchanged");
}

static void test_anim_scaled_bind(void)
{
    anim_local_t pose[] = {
        {.scale = {2, 1, 0.5f}, .rotation = quat_identity()},
        {.position = {1, 0, 0}, .scale = {2, 1, 0.5f},
         .rotation = quat_from_euler(vec_make(0, 45 * ANIM_DEG, 0))}
    };
    /* Invert S(parent) * T(child) * Ry(45) * S(child) in reverse order. */
    const float c = 0.70710678f;
    mat4_t inverse = {.m = {0.25f * c, 0, c, 0, 0, 1, 0, 0, -c, 0, 4 * c, 0,
                            -0.5f * c, 0, -2 * c, 1}};
    anim_joint_t joints[] = {
        {.parent = NN_NONE, .rest = pose[0], .inverse_bind = mat_scale(vec_make(0.5f, 1, 2))},
        {.parent = 0, .rest = pose[1], .inverse_bind = inverse}
    };
    anim_skeleton_t skeleton = {0};
    mat4_t model[ANIM_TEST_JOINTS] = {0};
    mat4_t skin[ANIM_TEST_JOINTS] = {0};
    anim_palette_t target = {.model = model, .skin = skin, .capacity = ANIM_TEST_JOINTS};
    if (!test_check(anim_skeleton_init(&skeleton, joints, 2) == ANIM_OK, "scaled skeleton"))
        return;
    test_check(anim_build_palette(skeleton, target, pose) == ANIM_OK &&
               test_anim_is_identity(skin[0]) && test_anim_is_identity(skin[1]),
               "nonuniform scale and rotated inverse bind");
}

static void test_anim_fixed(anim_skeleton_t skeleton)
{
    float times[] = {0, 0.5f, 1};
    float ends[] = {0, 1};
    anim_value_t move[] = {{.vector = {0, 0, 0}}, {.vector = {1, 0, 0}}, {.vector = {2, 0, 0}}};
    anim_value_t turn[] = {{.rotation = quat_identity()}, {.rotation = {.imaginary = {0, -1, 0}}}};
    anim_channel_t channels[] = {
        {.joint = 0, .path = ANIM_TRANSLATION, .interpolation = ANIM_STEP,
         .times_s = times, .values = move, .count = 3},
        {.joint = 0, .path = ANIM_ROTATION, .interpolation = ANIM_LINEAR,
         .times_s = ends, .values = turn, .count = 2}
    };
    anim_clip_t clip = {0};
    if (!test_check(anim_clip_init(&clip, skeleton, channels, 2) == ANIM_OK, "half turn"))
        return;
    anim_local_t pose[ANIM_TEST_JOINTS] = {0};
    anim_pose_t output = {.items = pose, .count = ANIM_TEST_JOINTS};
    anim_motion_t motion = {0};
    anim_player_t player = {.clip = &clip};
    test_check(anim_sample(&clip, output, nextafter(0.5, 0), false) == ANIM_OK &&
               pose[0].position.x == 0, "direct samples do not round to the next key");
    test_check(anim_step(&player, output, &motion, 1) == ANIM_OK &&
               fabsf(motion.yaw_rad + 180 * ANIM_DEG) < ANIM_EPS, "negative half turn");
    for (size_t hz = 30; hz <= 240; hz *= 2)
        test_anim_rate(&clip, output, hz);
}

static void test_anim_rate(const anim_clip_t *clip, anim_pose_t output, size_t hz)
{
    anim_motion_t motion = {0};
    anim_player_t player = {.clip = clip, .loop = true};
    bool valid = true;
    for (size_t tick = 1; tick <= hz && valid; tick++) {
        float step = tick == hz / 2 || tick == hz ? 1.0f : 0.0f;
        valid = anim_step(&player, output, &motion, 1.0 / (double)hz) == ANIM_OK &&
                motion.translation.x == step &&
                fabsf(motion.yaw_rad + 180 * ANIM_DEG / (float)hz) < ANIM_EPS;
    }
    test_check(valid && player.time_s == 0, "fixed STEP keys, signed yaw and loop boundary");
}

static void test_anim_tail(anim_skeleton_t skeleton)
{
    float times[] = {0, 1, 2, 3, 4};
    anim_value_t turns[] = {
        {.rotation = quat_identity()},
        {.rotation = quat_from_euler(vec_make(0, 120 * ANIM_DEG, 0))},
        {.rotation = quat_from_euler(vec_make(0, 240 * ANIM_DEG, 0))},
        {.rotation = {.w = -1}},
        {.rotation = quat_from_euler(vec_make(0, 1e-7f, 0))}
    };
    anim_channel_t channel = {
        .joint = 0, .path = ANIM_ROTATION, .interpolation = ANIM_LINEAR,
        .times_s = times, .values = turns, .count = 5
    };
    anim_clip_t clip = {0};
    anim_local_t pose[ANIM_TEST_JOINTS] = {0};
    anim_pose_t output = {.items = pose, .count = ANIM_TEST_JOINTS};
    anim_motion_t motion = {0};
    anim_player_t player = {.clip = &clip, .loop = true, .time_s = 3};
    if (!test_check(anim_clip_init(&clip, skeleton, &channel, 1) == ANIM_OK, "turn clip"))
        return;
    test_check(anim_step(&player, output, &motion, 1) == ANIM_OK &&
               fabsf(motion.yaw_rad - 1e-7f) < 1e-9f, "small final yaw survives a full turn");
}

static void test_anim_blend(anim_local_t a, anim_local_t b)
{
    anim_local_t pose = {0};
    anim_pose_t output = {.items = &pose, .count = 1};
    test_check(anim_blend(output, &a, &b, 0) == ANIM_OK &&
               memcmp(&pose, &a, sizeof(pose)) == 0, "exact first pose");
    test_check(anim_blend(output, &a, &b, 1) == ANIM_OK &&
               memcmp(&pose, &b, sizeof(pose)) == 0, "exact last pose");
    test_check(anim_blend(output, &a, &b, 0.5f) == ANIM_OK &&
               fabsf(quat_euler(pose.rotation).y) < ANIM_EPS, "350 to 10 through zero");
    test_check(anim_blend(output, &pose, &b, 0) == ANIM_OK &&
               fabsf(quat_euler(pose.rotation).y) < ANIM_EPS, "aliased blend endpoint");
}

static void test_anim_fade(anim_local_t rest)
{
    anim_local_t a = rest;
    anim_local_t b = rest;
    anim_local_t pose = rest;
    anim_local_t snapshot = {0};
    anim_pose_t saved = {.items = &snapshot, .count = 1};
    anim_fade_t curve = {.duration_s = 1, .curve = EASE_QUAD_IN};
    a.rotation = quat_from_euler(vec_make(0, 350 * ANIM_DEG, 0));
    b.rotation = quat_from_euler(vec_make(0, 10 * ANIM_DEG, 0));
    b.position.x = 8;
    test_anim_blend(a, b);
    anim_transition_t fade = {0};
    anim_status_t status = anim_transition_begin(&fade, saved, &a, curve);
    if (!test_check(status == ANIM_OK, "begin quadratic transition"))
        return;
    test_check(anim_transition_step(&fade, &pose, &b, 0.5f) == ANIM_OK &&
               fade.weight == 0.25f && pose.position.x == 2, "quadratic fade");
    curve.curve = EASE_SMOOTHSTEP;
    status = anim_transition_begin(&fade, saved, &pose, curve);
    if (!test_check(status == ANIM_OK, "cancel quadratic transition"))
        return;
    test_check(anim_transition_step(&fade, &pose, &a, 0) == ANIM_OK &&
               pose.position.x == 2, "interrupt from displayed pose");
    for (size_t i = 0; i < ANIM_TEST_STEPS; i++) {
        float dt = 1.0f / (float)ANIM_TEST_STEPS;
        test_check(anim_transition_step(&fade, &pose, &a, dt) == ANIM_OK &&
                   fade.weight >= 0 && fade.weight <= 1 &&
                   fabsf(pose.position.x - 2 * (1 - fade.weight)) < ANIM_EPS,
                   "complementary weights");
    }
    test_check(fade.weight == 1 && pose.position.x == 0, "transition completes");
    test_anim_finish(a, b);
}

static void test_anim_finish(anim_local_t a, anim_local_t b)
{
    anim_local_t pose = a;
    anim_local_t snapshot = {0};
    anim_pose_t saved = {.items = &snapshot, .count = 1};
    anim_fade_t curve = {.duration_s = 1, .curve = EASE_LINEAR};
    anim_transition_t fade = {0};
    bool valid = anim_transition_begin(&fade, saved, &a, curve) == ANIM_OK;
    for (size_t i = 0; i < ANIM_TICKS_PER_SECOND && valid; i++) {
        float dt = 1.0f / (float)ANIM_TICKS_PER_SECOND;
        valid = anim_transition_step(&fade, &pose, &b, dt) == ANIM_OK;
    }
    test_check(valid && fade.weight == 1 && memcmp(&pose, &b, sizeof(b)) == 0,
               "fixed linear transition reaches the exact target on time");
}

static void test_anim_vertices(void)
{
    anim_weights_t vertex = {.joints = {0, 1}, .weights = {1, 3}};
    test_check(anim_normalize_weights(&vertex, 2) == ANIM_OK &&
               vertex.weights[0] == 0.25f && vertex.weights[1] == 0.75f, "normalize influences");
    test_check(anim_normalize_weights(&vertex, 1) == ANIM_ERR_ARG, "invalid joint");
    vertex = (anim_weights_t){0};
    test_check(anim_normalize_weights(&vertex, 1) == ANIM_ERR_ARG, "zero weight total");
    mat4_t palette[] = {mat_identity(), mat_mul(mat_translate(vec_make(3, 0, 0)),
                                               mat_scale(vec_make(2, 1, 1)))};
    test_check(anim_compute_radius(1, palette, 2) == 5, "animated bounds");
}

static bool test_anim_is_identity(mat4_t matrix)
{
    mat4_t identity = mat_identity();
    for (size_t i = 0; i < MAT_FLOATS; i++) {
        if (fabsf(matrix.m[i] - identity.m[i]) > ANIM_EPS)
            return false;
    }
    return true;
}
