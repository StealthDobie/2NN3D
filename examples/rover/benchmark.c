/* benchmark.c: play tests/replay/push-jump.nnrp in the solo Rover scene. */

#include <assert.h>
#include <inttypes.h>
#include <stdio.h>

#include "nn3d/host.h"
#include "nn3d/perf.h"
#include "nn3d/replay.h"
#include "selftest.h"

enum { BENCHMARK_STEPS = 300, BENCHMARK_ACTIONS = 3 };

static const double BENCHMARK_HITCH_MULTIPLE = 2.0;

/* v1 stores slots, not names. Slot 2 is jump in this fixture and rise in Rover. */
static const size_t BENCHMARK_IDS[BENCHMARK_ACTIONS] = {
    DEMO_ACTION_FORWARD, DEMO_ACTION_STRAFE, DEMO_ACTION_JUMP
};

typedef struct {
    perf_t perf;
    uint64_t hashes[BENCHMARK_STEPS];
    uint64_t swap_intervals_ns[PERF_FRAME_CAPACITY];
    uint64_t previous_swap_ns;
    int32_t width_px;
    int32_t height_px;
} benchmark_t;

/* The native scripted check owns one run for the lifetime of the process. */
static replay_step_t benchmark_steps[BENCHMARK_STEPS];

/* Emit the live starting state, settings and ordered mapping for the runner. */
static selftest_status_t benchmark_describe(const rover_t *rover, const benchmark_t *run);

/* Set absolute heading and chase pitch, advance one tick and time through swap.
 * Reject a resized window. Hashing occurs outside the timed interval. */
static selftest_status_t benchmark_tick(rover_t *rover, benchmark_t *run, size_t index);

/* Commit the timed tick and the interval from the previous completed swap. */
static selftest_status_t benchmark_finish_frame(benchmark_t *run, const rover_t *rover);

/* Emit the completed history only after the final capture passes. */
static selftest_status_t benchmark_report(const benchmark_t *run);

selftest_status_t benchmark_run(rover_t *rover, const char *replay_path, const char *frame_path)
{
    if (!rover || !replay_path || !frame_path)
        return SELFTEST_ERR_ARG;
    replay_config_t config = {.step_s = 1.0f / ROVER_SIM_HZ, .actions = BENCHMARK_ACTIONS};
    replay_t replay = {0};
    if (replay_init(&replay, benchmark_steps, BENCHMARK_STEPS, config) != REPLAY_OK)
        return SELFTEST_ERR_RUN;
    if (replay_load(&replay, replay_path) != REPLAY_OK || replay.count != BENCHMARK_STEPS)
        return SELFTEST_ERR_FILE;
    benchmark_t run = {0};
    if (perf_init(&run.perf, PERF_FRAME_CAPACITY, BENCHMARK_HITCH_MULTIPLE) != PERF_OK)
        return SELFTEST_ERR_RUN;
    window_drawable_size(rover->window, &run.width_px, &run.height_px);
    if (benchmark_describe(rover, &run) != SELFTEST_OK)
        return SELFTEST_ERR_RUN;
    input_script_enable(&rover->input, true);
    for (size_t tick = 0; tick < BENCHMARK_STEPS; tick++) {
        if (benchmark_tick(rover, &run, tick) != SELFTEST_OK)
            return SELFTEST_ERR_RUN;
    }
    /* Redraw the last pose without stepping or timing the readback. */
    if (rover_draw(rover, false) != ROVER_OK)
        return SELFTEST_ERR_RUN;
    selftest_status_t capture = selftest_picture(rover, frame_path);
    if (capture != SELFTEST_OK)
        return capture;
    return benchmark_report(&run);
}

static selftest_status_t benchmark_describe(const rover_t *rover, const benchmark_t *run)
{
    assert(rover && run);
    assert(rover->window && !rover->convoy);
    uint64_t initial = 0;
    if (replay_hash(&rover->physics, &initial) != REPLAY_OK)
        return SELFTEST_ERR_RUN;
    const control_tuning_t *tuning = &rover->control.cfg.tuning;
    printf("build\t%s\n", ROVER_NATIVE_BUILD);
    printf("device\t%s\n", render_device_name());
    printf("window\t%d %d %d\n", (int)run->width_px, (int)run->height_px,
           (int)window_has_vsync(rover->window));
    printf("initial\t%016" PRIx64 "\n", initial);
    printf("grayscale\t%d\n", (int)render_post_is_live(&rover->grayscale));
    printf("tuning\t%d %.9g %.9g %.9g %.9g\n", ROVER_SIM_HZ, tuning->accel_mps2,
           tuning->max_speed_mps, tuning->jump_mps, rover->camera.cfg.lens.fov_y_rad);
    for (size_t slot = 0; slot < BENCHMARK_ACTIONS; slot++)
        printf("action\t%zu\n", BENCHMARK_IDS[slot]);
    return ferror(stdout) ? SELFTEST_ERR_FILE : SELFTEST_OK;
}

static selftest_status_t benchmark_tick(rover_t *rover, benchmark_t *run, size_t index)
{
    assert(rover && run);
    assert(index < BENCHMARK_STEPS);
    int32_t width_px = 0;
    int32_t height_px = 0;
    window_drawable_size(rover->window, &width_px, &height_px);
    if (width_px != run->width_px || height_px != run->height_px)
        return SELFTEST_ERR_RUN;
    const replay_step_t *step = &benchmark_steps[index];
    for (size_t slot = 0; slot < BENCHMARK_ACTIONS; slot++) {
        bool pressed = (step->pressed & (UINT32_C(1) << slot)) != 0;
        input_script_axis(&rover->input, BENCHMARK_IDS[slot], step->axes[slot]);
        input_script_press(&rover->input, BENCHMARK_IDS[slot], pressed);
    }
    vec3_t euler = vec_make(0, step->look.yaw_rad, 0);
    if (scene_set_euler_immediate(&rover->scene, rover->demo.player.node, euler) != SCENE_OK)
        return SELFTEST_ERR_RUN;
    camera_chase_t chase = rover->camera.cfg.chase;
    float boom = chase.boom_min_rad - step->look.pitch_rad;
    rover->camera.boom_rad = vec_clampf(boom, chase.boom_min_rad, chase.boom_max_rad);
    if (perf_frame_begin(&run->perf, host_ticks_ns()) != PERF_OK)
        return SELFTEST_ERR_RUN;
    if (rover_tick(rover) != ROVER_OK || rover_draw(rover, false) != ROVER_OK)
        return SELFTEST_ERR_RUN;
    window_swap(rover->window);
    if (benchmark_finish_frame(run, rover) != SELFTEST_OK)
        return SELFTEST_ERR_RUN;
    if (replay_hash_nodes(&rover->physics, &run->hashes[index], NULL, 0) != REPLAY_OK)
        return SELFTEST_ERR_RUN;
    return SELFTEST_OK;
}

static selftest_status_t benchmark_finish_frame(benchmark_t *run, const rover_t *rover)
{
    assert(run && rover);
    assert(run->perf.next < PERF_FRAME_CAPACITY);
    uint64_t now_ns = host_ticks_ns();
    uint64_t previous_ns = run->previous_swap_ns;
    if (previous_ns != 0) {
        if (now_ns <= previous_ns)
            return SELFTEST_ERR_RUN;
        run->swap_intervals_ns[run->perf.next] = now_ns - previous_ns;
    }
    run->previous_swap_ns = now_ns;
    if (perf_frame_end(&run->perf, now_ns, 1, rover->renderer.stats) != PERF_OK)
        return SELFTEST_ERR_RUN;
    return SELFTEST_OK;
}

static selftest_status_t benchmark_report(const benchmark_t *run)
{
    assert(run != NULL);
    assert(run->perf.count == PERF_FRAME_CAPACITY);
    perf_summary_t summary = {0};
    if (perf_summarize(&run->perf, &summary) != PERF_OK)
        return SELFTEST_ERR_RUN;
    for (size_t i = 0; i < BENCHMARK_STEPS; i++)
        printf("hash\t%016" PRIx64 "\n", run->hashes[i]);
    uint64_t calls = 0;
    uint64_t triangles = 0;
    for (size_t i = 0; i < run->perf.count; i++) {
        size_t slot = (run->perf.next + i) % PERF_FRAME_CAPACITY;
        const perf_render_t *draw = &run->perf.frames[slot].render;
        calls += draw->draw_calls;
        triangles += draw->triangles;
        printf("swap_interval_ns\t%" PRIu64 "\n", run->swap_intervals_ns[slot]);
    }
    printf("window_stats\t%zu %.1f %" PRIu64 " %" PRIu64 " %" PRIu64 "\n",
           run->perf.count, summary.median_ns, summary.p99_ns, summary.worst_ns, calls);
    printf("triangles\t%" PRIu64 "\n", triangles);
    return ferror(stdout) ? SELFTEST_ERR_FILE : SELFTEST_OK;
}
