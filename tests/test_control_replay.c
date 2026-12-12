/* test_control_replay.c: compare the authoritative trace with isolated player steps. */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "nn3d/control_replay.h"
#include "nn3d/prediction.h"
#include "nn3d/replay.h"
#include "test.h"

enum {
    CONTROL_TEST_FORWARD, CONTROL_TEST_STRAFE, CONTROL_TEST_RISE, CONTROL_TEST_LOOK_X,
    CONTROL_TEST_LOOK_Y, CONTROL_TEST_JUMP,
    CONTROL_TEST_SETTLE_STEPS = 120,
    CONTROL_TEST_REVERSE = 120,
    CONTROL_TEST_REPLAY_STEPS = CONTROL_TEST_REVERSE + CONTROL_TEST_REVERSE,
    CONTROL_TEST_REPLAY_JUMP = 80,
    CONTROL_TEST_YAW_PERIOD = 4
};

static const float CONTROL_TEST_STEP_S = 1.0f / 60.0f;
static const float CONTROL_TEST_RADIUS_M = 0.5f;
static const float CONTROL_TEST_GROUND_CELL_M = 8.0f;

/* Keep the scene copies and physics scratch off both the stack and permanent storage. */
typedef struct {
    scene_t scene;
    scene_t display;
    physics_world_t physics;
    physics_world_t scratch;
    terrain_t terrain;
    input_t input;
    control_t control;
    size_t node;
    size_t body;
} control_rig_t;

/* Settle a scripted sphere on a flat grid. The caller releases the terrain on all paths. */
static bool test_control_setup(control_rig_t *rig);

/* Check the entire mutable tail, including future controller fields. */
static void test_control_saved_fields(control_rig_t *rig);

/* Advance one scripted command and return its gameplay hash. */
static uint64_t test_control_tick(control_rig_t *rig, physics_world_t *scratch, size_t tick);

/* Compare a full step trace to isolated replay from the same checkpoint. */
static void test_control_resimulate(control_rig_t *rig);

/* Rendering a correction also respects a separate manual display matrix. */
static void test_control_draw(const control_rig_t *rig, scene_t *display);

/* Restore and replay while a trigger is about to hand an overlap to its peer. */
static void test_control_handoff(control_rig_t *rig);

/* A recycled player slot rejects both replay and restoration of the old lifetime. */
static void test_control_stale(control_rig_t *rig, const control_state_t *saved);

void test_control_replay_run(void)
{
    control_rig_t *rig = calloc(1, sizeof(*rig));
    if (!test_check(rig != NULL, "allocate replay fixture"))
        return;
    if (test_control_setup(rig)) {
        test_control_saved_fields(rig);
        test_control_resimulate(rig);
        test_control_draw(rig, &rig->display);
    }
    terrain_deinit(&rig->terrain);
    if (test_control_setup(rig))
        test_control_handoff(rig);
    terrain_deinit(&rig->terrain);
    free(rig);
}

static bool test_control_setup(control_rig_t *rig)
{
    vec3_t start = {.y = CONTROL_TEST_RADIUS_M};
    if (!test_check(input_init(&rig->input, (input_map_t){0}) == INPUT_OK &&
                    scene_init(&rig->scene) == SCENE_OK &&
                    physics_init(&rig->physics, &rig->scene) == PHYSICS_OK &&
                    terrain_init_flat(&rig->terrain, TERRAIN_MIN_GRID,
                                      CONTROL_TEST_GROUND_CELL_M, 0) == TERRAIN_OK &&
                    test_add_root(&rig->scene, &rig->node, start), "control rig"))
        return false;
    physics_desc_t desc = {
        .node = rig->node, .shape = PHYSICS_SHAPE_SPHERE,
        .radius_m = CONTROL_TEST_RADIUS_M, .inverse_mass = 1
    };
    control_cfg_t cfg = {
        .scene = &rig->scene, .physics = &rig->physics, .input = &rig->input,
        .actions = {.forward = CONTROL_TEST_FORWARD, .strafe = CONTROL_TEST_STRAFE,
                    .rise = CONTROL_TEST_RISE, .look_x = CONTROL_TEST_LOOK_X,
                    .look_y = CONTROL_TEST_LOOK_Y, .jump = CONTROL_TEST_JUMP},
        .tuning = {.accel_mps2 = 20, .jump_mps = 5, .fly_mps = 6, .yaw_per_px = 0.01f,
                   .pitch_per_px = 0.01f, .pitch_limit_rad = 1}
    };
    input_script_enable(&rig->input, true);
    if (!test_check(physics_add(&rig->physics, &rig->body, desc) == PHYSICS_OK &&
                    control_init(&rig->control, cfg) == CONTROL_OK &&
                    control_attach(&rig->control, rig->node, rig->body, CONTROL_DRIVE_PHYSICS)
                        == CONTROL_OK, "control rig body"))
        return false;
    for (size_t i = 0; i < CONTROL_TEST_SETTLE_STEPS; ++i) {
        scene_update(&rig->scene);
        if (!test_check(control_drive(&rig->control, CONTROL_TEST_STEP_S) == CONTROL_OK &&
                        physics_step(&rig->physics, &rig->terrain, CONTROL_TEST_STEP_S)
                            == PHYSICS_OK, "rig settles"))
            return false;
    }
    return true;
}

static void test_control_saved_fields(control_rig_t *rig)
{
    _Static_assert(sizeof(control_state_t) <= PREDICTION_STATE_BYTES, "checkpoint fits");
    _Static_assert(offsetof(control_t, jump_latched) ==
                   offsetof(control_t, drive) + sizeof(control_drive_t), "mutable tail");
    control_t *control = &rig->control;
    control_state_t initial = {0};
    if (!test_check(control_save(control, &initial) == CONTROL_OK, "save controller"))
        return;
    unsigned char *fields = (unsigned char *)control + offsetof(control_t, jump_latched);
    control_state_t changed = {0};
    memset(fields, 1, sizeof(changed.runtime));
    if (!test_check(control_save(control, &changed) == CONTROL_OK, "capture changed fields"))
        return;
    memset(fields, 0, sizeof(changed.runtime));
    test_check(control_restore(control, &changed) == CONTROL_OK, "restore changed fields");
    bool complete = true;
    for (size_t i = 0; i < sizeof(changed.runtime); ++i)
        complete = complete && fields[i] == 1;
    test_check(complete, "every mutable controller byte survives local rollback");
    test_check(control_restore(control, &initial) == CONTROL_OK, "restore the starting state");
}

static uint64_t test_control_tick(control_rig_t *rig, physics_world_t *scratch, size_t tick)
{
    control_t *control = &rig->control;
    float forward = tick < CONTROL_TEST_REVERSE ? 1.0f : -1.0f;
    float look = tick % CONTROL_TEST_YAW_PERIOD ? 1.0f : 1.0f - (float)CONTROL_TEST_YAW_PERIOD;
    input_script_axis(&rig->input, CONTROL_TEST_FORWARD, forward);
    input_script_axis(&rig->input, CONTROL_TEST_LOOK_X, look);
    input_script_press(&rig->input, CONTROL_TEST_JUMP, tick == CONTROL_TEST_REPLAY_JUMP);
    test_check(control_look(control) == CONTROL_OK && control_latch(control) == CONTROL_OK,
               "fixed look and jump");
    scene_update(&rig->scene);
    test_check(control_drive(control, CONTROL_TEST_STEP_S) == CONTROL_OK, "apply command");
    physics_step_context_t context = { .scratch = scratch, .terrain = &rig->terrain };
    physics_status_t status = scratch == NULL
        ? physics_step(&rig->physics, &rig->terrain, CONTROL_TEST_STEP_S)
        : physics_step_single(&rig->physics, control->body, context, CONTROL_TEST_STEP_S);
    test_check(status == PHYSICS_OK, "predicted player step");
    scene_update(&rig->scene);
    input_end_frame(&rig->input);
    uint64_t hash = 0;
    test_check(replay_hash(&rig->physics, &hash) == REPLAY_OK, "hash the predicted step");
    return hash;
}

static void test_control_resimulate(control_rig_t *rig)
{
    control_t *control = &rig->control;
    control->cfg.tuning.max_speed_mps = 4;
    control->cfg.tuning.coyote_steps = 3;
    control->cfg.tuning.jump_buffer_steps = 4;
    control->cfg.tuning.fall_gravity = 2;
    control->jump_latched = true;
    control->coyote_left = 2;
    control->jump_buffer.remaining = 3;
    control->rising = true;
    control_state_t saved = {0};
    if (!test_check(control_save(control, &saved) == CONTROL_OK, "checkpoint before a jump"))
        return;
    uint64_t expected[CONTROL_TEST_REPLAY_STEPS] = {0};
    for (size_t tick = 0; tick < CONTROL_TEST_REPLAY_STEPS; ++tick)
        expected[tick] = test_control_tick(rig, NULL, tick);
    physics_report_t report = {0};
    memcpy(&report, &rig->physics.report, sizeof(report));
    if (!test_check(control_restore(control, &saved) == CONTROL_OK && control->jump_latched &&
                    control->coyote_left == 2 && control->jump_buffer.remaining == 3 &&
                    control->rising, "restore buffered jump, grace and rising state"))
        return;
    for (size_t tick = 0; tick < CONTROL_TEST_REPLAY_STEPS; ++tick) {
        if (!test_check(test_control_tick(rig, &rig->scratch, tick) == expected[tick],
                        "single-body re-step matches the full trace"))
            return;
    }
    test_check(!memcmp(&report, &rig->physics.report, sizeof(report)),
               "re-simulation never publishes new contacts");
}

static void test_control_draw(const control_rig_t *rig, scene_t *display)
{
    if (!test_check(scene_interpolate(&rig->scene, display, 1) == SCENE_OK, "display pose"))
        return;
    const control_t *control = &rig->control;
    size_t slot = rig->node;
    vec3_t position = display->nodes[slot].position;
    vec3_t before = vec_add(position, vec_make(0.5f, 0, 0));
    control_frame_t frame = {
        .position = position, .frequency_hz = 3, .dt_s = CONTROL_TEST_STEP_S
    };
    ease_spring_vec_t error = {0};
    test_check(control_correct(&error, before, position, 1) == CONTROL_OK &&
               control_present(control, display, &error, frame) == CONTROL_OK &&
               error.value.x > 0 && error.value.x < 0.5f, "smooth a small correction");
    vec3_t cached = display->nodes[slot].position;
    mat4_t local = mat_from_trs(position, vec_make(0, 1, 0), vec_make(2, 3, 4));
    test_check(scene_set_local(display, slot, local) == SCENE_OK &&
               control_present(control, display, &error, frame) == CONTROL_OK,
               "display the next correction on a manual root");
    mat4_t drawn = display->nodes[slot].world;
    test_check(test_near_vec(mat_translation(drawn), vec_add(position, error.value)) &&
               test_near_vec(mat_right(drawn), mat_right(local)) &&
               test_near_vec(display->nodes[slot].position, cached) &&
               test_near_vec(rig->scene.nodes[slot].position, position),
               "move only the active display root without changing its basis");
    test_check(control_correct(&error, before, position, 0) == CONTROL_OK &&
               vec_near(error.value, vec_zero(), 0), "snap beyond the cap");
    frame.position.x = NAN;
    test_check(control_present(control, display, &error, frame) == CONTROL_ERR_ARG &&
               !memcmp(&drawn, &display->nodes[slot].world, sizeof(drawn)),
               "reject nonfinite display poses before writing");
}

static void test_control_handoff(control_rig_t *rig)
{
    physics_world_t *world = &rig->physics;
    world->gravity_mps2 = vec_zero();
    control_state_t saved = {0};
    size_t peer = NN_NONE;
    physics_desc_t sensor = {.radius_m = 1, .trigger = true};
    if (!test_check(control_save(&rig->control, &saved) == CONTROL_OK &&
                    test_add_root(&rig->scene, &sensor.node, vec_zero()) &&
                    physics_add(world, &peer, sensor) == PHYSICS_OK, "add a second trigger"))
        return;
    world->bodies[rig->body].trigger = true;
    if (!test_check(physics_step(world, NULL, CONTROL_TEST_STEP_S) == PHYSICS_OK &&
                    world->report.count == 1 &&
                    world->report.events[0].kind == PHYSICS_TRIGGER_BEGIN &&
                    world->report.events[0].a.slot == rig->body, "player owns the overlap"))
        return;
    world->bodies[rig->body].trigger = false;
    physics_step_context_t step = {.scratch = &rig->scratch};
    if (!test_check(control_restore(&rig->control, &saved) == CONTROL_OK &&
                    physics_step_single(world, saved.ref, step, CONTROL_TEST_STEP_S) ==
                        PHYSICS_OK &&
                    world->report.count == 1 &&
                    world->report.events[0].kind == PHYSICS_TRIGGER_BEGIN,
                    "replay preserves the pending trigger handoff"))
        return;
    vec3_t away = vec_make(5, 0, 0);
    test_check(scene_set_position(&rig->scene, sensor.node, away) == SCENE_OK &&
               physics_step(world, NULL, CONTROL_TEST_STEP_S) == PHYSICS_OK &&
               world->report.count == 1 && world->report.events[0].kind == PHYSICS_TRIGGER_END &&
               world->report.events[0].a.slot == peer, "remaining trigger reports one exit");
    test_control_stale(rig, &saved);
}

static void test_control_stale(control_rig_t *rig, const control_state_t *saved)
{
    physics_desc_t desc = {.node = rig->node, .radius_m = CONTROL_TEST_RADIUS_M, .inverse_mass = 1};
    physics_world_t *world = &rig->physics;
    if (!test_check(physics_remove(world, rig->body) == PHYSICS_OK &&
                    physics_add(world, &rig->body, desc) == PHYSICS_OK &&
                    rig->body == saved->ref.slot, "recycle the player slot"))
        return;
    physics_step_context_t step = {.scratch = &rig->scratch};
    test_check(physics_step_single(world, saved->ref, step, CONTROL_TEST_STEP_S) ==
                   PHYSICS_ERR_STALE &&
               control_attach(&rig->control, rig->node, rig->body, CONTROL_DRIVE_PHYSICS) ==
                   CONTROL_OK &&
               control_restore(&rig->control, saved) == CONTROL_ERR_ARG,
               "a new lifetime cannot use the old checkpoint");
}
