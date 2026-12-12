/* test_control.c: mouse look, the jump latch, and free flight. */

#include <math.h>

#include "nn3d/control.h"
#include "nn3d/path.h"
#include "nn3d/replay.h"
#include "test.h"

enum {
    CONTROL_TEST_FORWARD = 0,
    CONTROL_TEST_STRAFE = 1,
    CONTROL_TEST_RISE = 2,
    CONTROL_TEST_LOOK_X = 3,
    CONTROL_TEST_LOOK_Y = 4,
    CONTROL_TEST_JUMP = 5,
    CONTROL_TEST_ACTIONS,
    CONTROL_TEST_LIVE_STEPS = 4,
    CONTROL_TEST_SETTLE_STEPS = 120
};

static const float CONTROL_TEST_STEP_S = 1.0f / 60.0f;
static const float CONTROL_TEST_RADIUS_M = 0.5f;
static const float CONTROL_TEST_GROUND_CELL_M = 8.0f;
static const float CONTROL_TEST_LOOK_PX = 100.0f;
static const float CONTROL_TEST_HUGE_PX = 100000.0f;

static const control_tuning_t CONTROL_TEST_TUNING = {
    .accel_mps2 = 20.0f,
    .jump_mps = 5.0f,
    .fly_mps = 6.0f,
    .yaw_per_px = 0.01f,
    .pitch_per_px = 0.01f,
    .pitch_limit_rad = 1.0f
};

/* One sphere body resting on flat ground with a controller bound to it. */
typedef struct {
    scene_t scene;
    physics_world_t physics;
    terrain_t terrain;
    input_t input;
    control_t control;
    size_t node;
    size_t body;
} control_rig_t;

typedef struct {
    replay_t replay;
    replay_step_t storage[CONTROL_TEST_LIVE_STEPS];
    uint64_t hashes[CONTROL_TEST_LIVE_STEPS];
    vec3_t angles;
} control_test_recording_t;

typedef struct {
    float mouse_x;
    bool jump;
    size_t steps;
} control_test_frame_t;

/* Builds the rig with scripted input and lets the sphere settle.
 * False when setup fails; the caller still calls test_control_rig_deinit. */
static bool test_control_rig_init(control_rig_t *rig);

/* Releases the rig's terrain. */
static void test_control_rig_deinit(control_rig_t *rig);

/* Runs fixed physics steps with the controller driving. */
static bool test_control_step(control_rig_t *rig, size_t steps);

/* A jump pressed on a frame that runs no step still happens on the next. */
static void test_control_jump_latch(void);

/* Mouse right turns the body right, which decreases yaw. */
static void test_control_look(void);

/* Frame-driven mouse rotation is immediate while fixed-step position still interpolates. */
static void test_control_between_steps(void);

/* The same held stick and one mouse delta give the same rotation at two rates. */
static void test_control_pad(void);

/* Kinematic flight moves along the view and clamps pitch. */
static void test_control_free(void);

/* Unattached and NULL controllers are rejected. */
static void test_control_errors(void);

/* Reuse of the controller's bound slots must not steer their replacement occupants. */
static void test_control_replaced(void);

/* Captures live keyboard and mouse input, then compares a new world's playback tick by tick. */
static void test_control_replay(const char *dir);

/* Records a short session with a zero-step frame and a two-step frame. */
static bool test_control_record(control_rig_t *rig, control_test_recording_t *take);

/* Applies live frame input before recording the state consumed by each step. */
static bool test_control_record_frame(control_rig_t *rig, control_test_recording_t *take,
                                      control_test_frame_t frame);

/* Plays a saved session with one step per frame and compares the live hashes. */
static bool test_control_play(control_rig_t *rig, const control_test_recording_t *take);

void test_control_run(const char *dir)
{
    test_control_replay(dir);
    test_control_replaced();
    test_control_jump_latch();
    test_control_look();
    test_control_pad();
    test_control_between_steps();
    test_control_free();
    test_control_errors();
}

static bool test_control_rig_init(control_rig_t *rig)
{
    input_map_t no_binds = { .axes = NULL, .axis_count = 0, .edges = NULL, .edge_count = 0 };
    vec3_t start = vec_make(0.0f, CONTROL_TEST_RADIUS_M, 0.0f);

    rig->terrain = (terrain_t){ .height_m = NULL };
    bool built = input_init(&rig->input, no_binds) == INPUT_OK
              && scene_init(&rig->scene) == SCENE_OK
              && physics_init(&rig->physics, &rig->scene) == PHYSICS_OK
              && terrain_init_flat(&rig->terrain, TERRAIN_MIN_GRID, CONTROL_TEST_GROUND_CELL_M,
                                   0.0f) == TERRAIN_OK
              && test_add_root(&rig->scene, &rig->node, start);
    if (!test_check(built, "control rig"))
        return false;

    physics_desc_t desc = {
        .node = rig->node,
        .shape = PHYSICS_SHAPE_SPHERE,
        .radius_m = CONTROL_TEST_RADIUS_M,
        .inverse_mass = 1.0f
    };
    control_cfg_t cfg = {
        .scene = &rig->scene,
        .physics = &rig->physics,
        .input = &rig->input,
        .actions = {
            .forward = CONTROL_TEST_FORWARD, .strafe = CONTROL_TEST_STRAFE,
            .rise = CONTROL_TEST_RISE, .look_x = CONTROL_TEST_LOOK_X,
            .look_y = CONTROL_TEST_LOOK_Y, .jump = CONTROL_TEST_JUMP
        },
        .tuning = CONTROL_TEST_TUNING
    };
    input_script_enable(&rig->input, true);
    built = physics_add(&rig->physics, &rig->body, desc) == PHYSICS_OK
         && control_init(&rig->control, cfg) == CONTROL_OK
         && control_attach(&rig->control, rig->node, rig->body, CONTROL_DRIVE_PHYSICS)
            == CONTROL_OK;
    if (!test_check(built, "control rig body"))
        return false;
    return test_check(test_control_step(rig, (size_t)CONTROL_TEST_SETTLE_STEPS), "rig settles");
}

static void test_control_rig_deinit(control_rig_t *rig)
{
    terrain_deinit(&rig->terrain);
}

static bool test_control_step(control_rig_t *rig, size_t steps)
{
    for (size_t step = 0; step < steps; step++) {
        scene_update(&rig->scene);
        if (control_drive(&rig->control, CONTROL_TEST_STEP_S) != CONTROL_OK)
            return false;
        if (physics_step(&rig->physics, &rig->terrain, CONTROL_TEST_STEP_S) != PHYSICS_OK)
            return false;
    }
    return true;
}

static void test_control_jump_latch(void)
{
    control_rig_t rig;
    vec3_t velocity = vec_zero();
    bool grounded = false;

    if (!test_control_rig_init(&rig)) {
        test_control_rig_deinit(&rig);
        return;
    }
    physics_grounded(&rig.physics, &grounded, rig.body);
    test_check(grounded, "sphere rests before the jump");

    /* Frame one: the press arrives but the frame is too short to step. */
    input_script_press(&rig.input, CONTROL_TEST_JUMP, true);
    test_check(control_latch(&rig.control) == CONTROL_OK, "latch");
    input_script_press(&rig.input, CONTROL_TEST_JUMP, false);

    /* Frame two: no press this frame, one step runs. */
    test_check(control_latch(&rig.control) == CONTROL_OK, "latch again");
    test_check(test_control_step(&rig, 1), "step after latch");
    physics_velocity(&rig.physics, &velocity, rig.body);
    test_check(velocity.y > 0.0f, "jump survives a frame with no step");
    test_check(!rig.control.jump_latched, "latch is spent by the step");

    /* In the air a second press is spent without a second lift. */
    input_script_press(&rig.input, CONTROL_TEST_JUMP, true);
    control_latch(&rig.control);
    input_script_press(&rig.input, CONTROL_TEST_JUMP, false);
    test_check(test_control_step(&rig, 1), "step in the air");
    test_check(!rig.control.jump_latched, "airborne press does not queue a jump");
    test_control_rig_deinit(&rig);
}

static void test_control_look(void)
{
    control_rig_t rig;
    vec3_t euler = vec_zero();

    if (!test_control_rig_init(&rig)) {
        test_control_rig_deinit(&rig);
        return;
    }
    input_script_axis(&rig.input, CONTROL_TEST_LOOK_X, CONTROL_TEST_LOOK_PX);
    input_script_axis(&rig.input, CONTROL_TEST_LOOK_Y, CONTROL_TEST_LOOK_PX);
    test_check(control_look(&rig.control) == CONTROL_OK, "look");
    scene_euler(&rig.scene, &euler, rig.node);
    test_check(test_near(euler.y, -CONTROL_TEST_LOOK_PX * CONTROL_TEST_TUNING.yaw_per_px),
               "mouse right decreases yaw");
    test_check(test_near(euler.x, 0.0f), "a driven body does not pitch");
    test_control_rig_deinit(&rig);
}

static void test_control_between_steps(void)
{
    control_rig_t rig = {0};
    if (!test_control_rig_init(&rig)) {
        test_control_rig_deinit(&rig);
        return;
    }
    input_axis_bind_t mouse = { .action = CONTROL_TEST_LOOK_X, .source = INPUT_SOURCE_MOUSE_X };
    input_map_t map = { .axes = &mouse, .axis_count = 1 };
    input_status_t mapped = input_init(&rig.input, map);
    if (!test_check(mapped == INPUT_OK, "mouse input map")) {
        test_control_rig_deinit(&rig);
        return;
    }
    static const struct {
        bool step;
        float position_x;
        float alpha;
        float expected_x;
    } frames[] = {{true, 8, 0.25f, 2}, {false, 8, 0.75f, 6}, {true, 16, 0, 8}};
    for (size_t i = 0; i < sizeof(frames) / sizeof(frames[0]); i++) {
        if (frames[i].step) {
            scene_status_t saved = scene_snapshot(&rig.scene);
            vec3_t next = vec_make(frames[i].position_x, 0, 0);
            scene_status_t moved = scene_set_position(&rig.scene, rig.node, next);
            test_check(saved == SCENE_OK && moved == SCENE_OK, "fixed-step endpoints");
        }
        input_feed_motion(&rig.input, (input_motion_t){ .delta_x = 10 });
        control_status_t look = control_look(&rig.control);
        scene_t view = {0};
        scene_status_t status = scene_interpolate(&rig.scene, &view, frames[i].alpha);
        test_check(look == CONTROL_OK && status == SCENE_OK, "mouse frame presentation");
        float yaw = -(float)(i + 1) * 10 * CONTROL_TEST_TUNING.yaw_per_px;
        vec3_t expected = mat_forward(mat_rotate_y(yaw));
        test_check(test_near_vec(mat_forward(view.nodes[rig.node].world), expected),
                   "each mouse delta is visible in full on this frame");
        test_check(test_near(view.nodes[rig.node].position.x, frames[i].expected_x),
                   "look preserves position history");
        input_end_frame(&rig.input);
    }
    test_control_rig_deinit(&rig);
}

static void test_control_pad(void)
{
    static const input_axis_bind_t axes[] = {
        { CONTROL_TEST_LOOK_X, INPUT_SOURCE_MOUSE_X, INPUT_KEY_NONE, INPUT_KEY_NONE },
        { CONTROL_TEST_LOOK_X, INPUT_SOURCE_PAD_RIGHT_X, INPUT_KEY_NONE, INPUT_KEY_NONE },
        { CONTROL_TEST_LOOK_Y, INPUT_SOURCE_PAD_RIGHT_Y, INPUT_KEY_NONE, INPUT_KEY_NONE }
    };
    static const size_t rates[] = { 60, 120 };
    input_map_t map = { .axes = axes, .axis_count = sizeof(axes) / sizeof(axes[0]) };
    control_rig_t rig;
    size_t node = 0;
    if (!test_control_rig_init(&rig) ||
        !test_check(test_add_root(&rig.scene, &node, vec_zero()), "pad look node")) {
        test_control_rig_deinit(&rig);
        return;
    }
    control_attach(&rig.control, node, NN_NONE, CONTROL_DRIVE_KINEMATIC);
    rig.control.cfg.tuning.pad_yaw_rad_s = 2.0f;
    rig.control.cfg.tuning.pad_pitch_rad_s = 1.0f;
    for (size_t i = 0; i < sizeof(rates) / sizeof(rates[0]); i++) {
        vec3_t applied = vec_zero();
        scene_set_euler_immediate(&rig.scene, node, vec_zero());
        input_init(&rig.input, map);
        input_feed_pad_axis(&rig.input, INPUT_SOURCE_PAD_RIGHT_X, 0.5f);
        input_feed_pad_axis(&rig.input, INPUT_SOURCE_PAD_RIGHT_Y, -0.5f);
        input_feed_motion(&rig.input, (input_motion_t){ .delta_x = 10.0f });
        float dt = 1.0f / (float)rates[i];
        for (size_t f = 0; f < rates[i]; f++) {
            test_check(control_look_frame(&rig.control, dt, &applied) == CONTROL_OK, "look frame");
            input_end_frame(&rig.input);
        }
        test_check(fabsf(applied.x - 0.5f) < 0.00001f && fabsf(applied.y + 1.1f) < 0.00001f,
                   "one second of stick plus one mouse delta");
    }
    test_check(control_look_frame(&rig.control, -1.0f, NULL) == CONTROL_ERR_ARG, "negative dt");
    test_check(control_look_frame(&rig.control, NAN, NULL) == CONTROL_ERR_ARG, "NaN dt");
    test_control_rig_deinit(&rig);
}

static void test_control_free(void)
{
    control_rig_t rig;
    size_t free_node = 0;
    vec3_t euler = vec_zero();
    vec3_t position = vec_zero();

    if (!test_control_rig_init(&rig)) {
        test_control_rig_deinit(&rig);
        return;
    }
    if (test_check(test_add_root(&rig.scene, &free_node, vec_zero()), "free node")) {
        control_attach(&rig.control, free_node, NN_NONE, CONTROL_DRIVE_KINEMATIC);
        input_script_axis(&rig.input, CONTROL_TEST_LOOK_Y, -CONTROL_TEST_HUGE_PX);
        vec3_t applied = vec_zero();
        test_check(control_look_capture(&rig.control, &applied) == CONTROL_OK &&
                   applied.x == CONTROL_TEST_TUNING.pitch_limit_rad, "capture clamped pitch");
        scene_euler(&rig.scene, &euler, free_node);
        test_check(test_near(euler.x, CONTROL_TEST_TUNING.pitch_limit_rad), "pitch is clamped");
        scene_set_euler(&rig.scene, free_node, vec_zero());
        scene_update(&rig.scene);
        input_script_axis(&rig.input, CONTROL_TEST_FORWARD, 1.0f);
        test_check(control_drive(&rig.control, 1.0f) == CONTROL_OK, "free drive");
        scene_position(&rig.scene, &position, free_node);
        test_check(test_near_vec(position, vec_make(0.0f, 0.0f, -CONTROL_TEST_TUNING.fly_mps)),
                   "free flight follows -Z at fly speed");
    }
    test_control_rig_deinit(&rig);
}

static void test_control_errors(void)
{
    control_rig_t rig;
    control_t fresh;
    control_cfg_t no_scene = { .scene = NULL };

    if (!test_control_rig_init(&rig)) {
        test_control_rig_deinit(&rig);
        return;
    }
    test_check(control_init(&fresh, no_scene) == CONTROL_ERR_ARG, "init without scene");
    test_check(control_init(&fresh, rig.control.cfg) == CONTROL_OK, "fresh init");
    test_check(control_look(&fresh) == CONTROL_ERR_ARG, "look unattached");
    test_check(control_drive(&fresh, CONTROL_TEST_STEP_S) == CONTROL_ERR_ARG, "drive unattached");
    test_check(control_attach(&fresh, rig.node, NN_NONE, CONTROL_DRIVE_PHYSICS)
               == CONTROL_ERR_ARG, "physics drive needs a body");
    test_check(control_drive(&rig.control, -1.0f) == CONTROL_ERR_ARG, "negative dt");
    test_check(control_latch(NULL) == CONTROL_ERR_ARG, "latch null");
    test_control_rig_deinit(&rig);
}

static void test_control_replaced(void)
{
    control_rig_t rig = {0};
    if (test_control_rig_init(&rig)) {
        physics_desc_t desc = { .node = rig.node };
        test_check(physics_remove(&rig.physics, rig.body) == PHYSICS_OK &&
                   physics_add(&rig.physics, &rig.body, desc) == PHYSICS_OK, "replace driven body");
        test_check(control_drive(&rig.control, CONTROL_TEST_STEP_S) == CONTROL_ERR_PHYSICS,
                   "controller rejects replacement body");
        test_check(scene_remove(&rig.scene, rig.node) == SCENE_OK &&
                   scene_add(&rig.scene, &rig.node, NN_NONE) == SCENE_OK, "replace driven node");
        test_check(control_look(&rig.control) == CONTROL_ERR_SCENE,
                   "controller rejects replacement node");
    }
    test_control_rig_deinit(&rig);
}

static void test_control_replay(const char *dir)
{
    control_rig_t rig = {0};
    control_test_recording_t take = {0};
    replay_config_t cfg = { .step_s = CONTROL_TEST_STEP_S, .actions = CONTROL_TEST_ACTIONS };
    char path[PATH_BYTES];
    if (!test_check(test_path(path, dir, "controller-live.nnrp") &&
                    replay_init(&take.replay, take.storage, CONTROL_TEST_LIVE_STEPS, cfg)
                    == REPLAY_OK, "live replay setup"))
        return;
    bool recorded = test_control_rig_init(&rig) && test_control_record(&rig, &take);
    test_control_rig_deinit(&rig);
    if (!test_check(recorded && replay_save(&take.replay, path) == REPLAY_OK &&
                    replay_load(&take.replay, path) == REPLAY_OK, "save and reload live recording"))
        return;
    bool matched = take.replay.count == CONTROL_TEST_LIVE_STEPS && test_control_rig_init(&rig) &&
                   test_control_play(&rig, &take);
    test_check(matched, "live controller and playback match every tick");
    test_control_rig_deinit(&rig);
}

static bool test_control_record(control_rig_t *rig, control_test_recording_t *take)
{
    static const input_axis_bind_t axes[] = {
        { .action = CONTROL_TEST_FORWARD, .source = INPUT_SOURCE_KEYS, .positive = INPUT_KEY_W },
        { .action = CONTROL_TEST_LOOK_X, .source = INPUT_SOURCE_MOUSE_X }
    };
    static const input_edge_bind_t jump = { .action = CONTROL_TEST_JUMP, .key = INPUT_KEY_SPACE };
    static const control_test_frame_t frames[] = {
        {17, true, 0}, {0, false, 2}, {-9, false, 1}, {0, false, 1}
    };
    input_map_t map = { .axes = axes, .axis_count = sizeof(axes) / sizeof(axes[0]),
                        .edges = &jump, .edge_count = 1 };
    if (input_init(&rig->input, map) != INPUT_OK)
        return false;
    input_feed_key(&rig->input, INPUT_KEY_W, true);
    for (size_t i = 0; i < sizeof(frames) / sizeof(frames[0]); i++) {
        if (!test_control_record_frame(rig, take, frames[i]))
            return false;
    }
    const replay_step_t *steps = take->storage;
    return take->replay.count == CONTROL_TEST_LIVE_STEPS && steps[0].look.yaw_rad < 0 &&
           steps[0].look.yaw_rad == steps[1].look.yaw_rad &&
           steps[2].look.yaw_rad > steps[1].look.yaw_rad && steps[0].pressed != 0 &&
           steps[1].pressed == 0 && rig->physics.bodies[rig->body].velocity_mps.y > 0;
}

static bool test_control_record_frame(control_rig_t *rig, control_test_recording_t *take,
                                      control_test_frame_t frame)
{
    input_feed_motion(&rig->input, (input_motion_t){ .delta_x = frame.mouse_x });
    input_feed_key(&rig->input, INPUT_KEY_SPACE, frame.jump);
    if (control_look_capture(&rig->control, &take->angles) != CONTROL_OK ||
        control_latch(&rig->control) != CONTROL_OK ||
        replay_latch(&take->replay, &rig->input) != REPLAY_OK)
        return false;
    replay_look_t look = { .yaw_rad = take->angles.y, .pitch_rad = take->angles.x };
    for (size_t i = 0; i < frame.steps; i++) {
        size_t tick = take->replay.count;
        if (replay_record(&take->replay, &rig->input, look) != REPLAY_OK ||
            !test_control_step(rig, 1) ||
            replay_hash(&rig->physics, &take->hashes[tick]) != REPLAY_OK)
            return false;
    }
    input_end_frame(&rig->input);
    return true;
}

static bool test_control_play(control_rig_t *rig, const control_test_recording_t *take)
{
    for (size_t i = 0; i < take->replay.count; i++) {
        replay_look_t look = {0};
        uint64_t hash = 0;
        if (replay_apply(&take->replay, &rig->input, &look, i) != REPLAY_OK)
            return false;
        vec3_t euler = vec_make(look.pitch_rad, look.yaw_rad, 0);
        if (scene_set_euler_immediate(&rig->scene, rig->node, euler) != SCENE_OK ||
            control_latch(&rig->control) != CONTROL_OK || !test_control_step(rig, 1) ||
            replay_hash(&rig->physics, &hash) != REPLAY_OK || hash != take->hashes[i])
            return false;
        input_end_frame(&rig->input);
    }
    return true;
}
