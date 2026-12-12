/* Exercises the frame recorder with synthetic timestamps. No platform clock is involved. */

#include <string.h>

#include "nn3d/perf.h"
#include "test.h"

enum { TEST_MS = 1000000, TEST_WINDOW = 100, TEST_OVERLAY_VERTS = 8192 };

/* The glyph comparisons exceed the WebAssembly stack. Both batches overwrite their vertices. */
static vec3_t test_perf_vertices[TEST_OVERLAY_VERTS];
static vec3_t test_perf_expected[TEST_OVERLAY_VERTS];

/* Records a duration in nanoseconds using a fixed origin. */
static bool test_perf_sample(perf_t *perf, uint64_t duration);

/* Checks empty, outlier and wrapped histories. */
static void test_perf_history(void);

/* Verifies the two middle ranks, strict hitch threshold and oldest-slot eviction. */
static void test_perf_wrap(void);

/* Checks scope ordering, repeated fixed steps and retention of per-frame measurements. */
static void test_perf_scopes(void);

/* Checks actual glyph geometry, including the missing GPU measurement and capacity rollback. */
static void test_perf_overlay(void);

/* Checks the expected text rows against the geometry the overlay actually submitted. */
static void test_perf_rows(const hud_batch_t *actual, const char *const *rows, size_t count);

void test_perf_run(void)
{
    test_perf_history();
    test_perf_wrap();
    test_perf_scopes();
    test_perf_overlay();
}

static bool test_perf_sample(perf_t *perf, uint64_t duration)
{
    return perf_frame_begin(perf, 0) == PERF_OK &&
           perf_frame_end(perf, duration, 0, (perf_render_t){0}) == PERF_OK;
}

static void test_perf_history(void)
{
    perf_t perf = {0};
    perf_summary_t stats = {0};
    test_check(perf_init(&perf, TEST_WINDOW, 2) == PERF_OK, "perf config");
    test_check(perf_summarize(&perf, &stats) == PERF_OK && stats.mean_ns == 0 &&
               stats.median_ns == 0 && stats.p99_ns == 0 && stats.worst_ns == 0 &&
               stats.hitches == 0 && stats.latest.total_ns == 0, "empty history");
    for (size_t i = 1; i < TEST_WINDOW; i++)
        test_check(test_perf_sample(&perf, 10 * TEST_MS), "10 ms frame");
    test_check(test_perf_sample(&perf, 50 * TEST_MS), "50 ms frame");
    test_check(perf_summarize(&perf, &stats) == PERF_OK && stats.mean_ns == 10400000 &&
               stats.median_ns == 10 * TEST_MS && stats.p99_ns == 10 * TEST_MS &&
               stats.worst_ns == 50 * TEST_MS && stats.hitches == 1, "one hitch in 100");
}

static void test_perf_wrap(void)
{
    perf_t perf = {0};
    perf_summary_t stats = {0};
    test_check(perf_init(&perf, 4, 2) == PERF_OK, "four-frame history");
    for (uint64_t i = 1; i <= 9; i++)
        test_check(test_perf_sample(&perf, i), "wrapped frame");
    test_check(perf_summarize(&perf, &stats) == PERF_OK && perf.count == 4 &&
               stats.mean_ns == 7.5 && stats.median_ns == 7.5 && stats.p99_ns == 9 &&
               stats.worst_ns == 9 && stats.latest.total_ns == 9, "oldest five evicted");
    test_check(perf_init(&perf, 3, 2) == PERF_OK, "three-frame history");
    test_check(test_perf_sample(&perf, 1) && test_perf_sample(&perf, 2) &&
               test_perf_sample(&perf, 4), "hitch threshold history");
    test_check(perf_summarize(&perf, &stats) == PERF_OK && stats.hitches == 0,
               "equal to threshold is not a hitch");
}

static void test_perf_scopes(void)
{
    perf_t perf = {0};
    test_check(perf_init(&perf, 0, 2) == PERF_ERR_ARG &&
               perf_frame_begin(&perf, 0) == PERF_ERR_ARG, "reject uninitialized recorder");
    test_check(perf_init(&perf, PERF_FRAME_CAPACITY, 2) == PERF_OK, "max history");
    test_check(perf_frame_begin(&perf, 10) == PERF_OK, "frame start");
    test_check(perf_scope_begin(&perf, PERF_SIMULATE, 11) == PERF_OK, "simulate start");
    test_check(perf_scope_begin(&perf, PERF_RENDER, 11) == PERF_ERR_STATE &&
               perf_scope_end(&perf, PERF_RENDER, 12) == PERF_ERR_STATE &&
               perf_scope_end(&perf, PERF_SIMULATE, 10) == PERF_ERR_STATE, "invalid scope order");
    test_check(perf_scope_end(&perf, PERF_SIMULATE, 13) == PERF_OK &&
               perf_scope_begin(&perf, PERF_SIMULATE, 13) == PERF_OK &&
               perf_scope_end(&perf, PERF_SIMULATE, 14) == PERF_OK, "two fixed steps");
    test_check(perf_scope_begin(&perf, PERF_RENDER, 14) == PERF_OK &&
               perf_scope_end(&perf, PERF_RENDER, 17) == PERF_OK, "render scope");
    test_check(perf_scope_begin(&perf, PERF_PRESENT, 17) == PERF_OK &&
               perf_frame_end(&perf, 18, 0, (perf_render_t){0}) == PERF_ERR_STATE &&
               perf_scope_end(&perf, PERF_PRESENT, 23) == PERF_OK, "present scope");
    perf_render_t draw = { .draw_calls = 5, .gpu_available = true, .gpu_ns = 700 };
    test_check(perf_frame_end(&perf, 24, 2, draw) == PERF_OK, "commit frame");
    perf_summary_t stats = {0};
    test_check(perf_summarize(&perf, &stats) == PERF_OK && stats.latest.total_ns == 14 &&
               stats.latest.scope_ns[PERF_SIMULATE] == 3 && stats.latest.scope_ns[PERF_RENDER] == 3
               && stats.latest.scope_ns[PERF_PRESENT] == 6 && stats.latest.fixed_steps == 2 &&
               stats.latest.render.gpu_ns == 700, "retain all scopes and measurements");
}

static void test_perf_overlay(void)
{
    hud_batch_t batch = { .vertices = test_perf_vertices, .capacity = TEST_OVERLAY_VERTS };
    hud_text_style_t style = { .pixel_size = 1 };
    perf_summary_t stats = { .latest = { .total_ns = 12 * TEST_MS,
                                         .scope_ns = { [PERF_PRESENT] = 9 * TEST_MS } } };
    test_check(perf_build_overlay(&batch, &stats, style) == PERF_OK, "build overlay");
    const char *missing[] = { "MEAN 0.00 P99 0.00 WORST 0.00 MS", "FPS 0.0  STEPS 0",
                              "CPU 3.00 MS  GPU N/A", "DRAWS 0  TRIS 0" };
    test_perf_rows(&batch, missing, 4);
    stats.mean_ns = 8 * TEST_MS;
    stats.p99_ns = 12 * TEST_MS;
    stats.worst_ns = 12 * TEST_MS;
    stats.latest.fixed_steps = 1;
    stats.latest.render = (perf_render_t){ .gpu_available = true, .gpu_ns = TEST_MS / 2,
                                           .draw_calls = 5, .triangles = 49 };
    batch.count = 0;
    test_check(perf_build_overlay(&batch, &stats, style) == PERF_OK, "build timed overlay");
    const char *timed[] = { "MEAN 8.00 P99 12.00 WORST 12.00 MS", "FPS 125.0  STEPS 1",
                            "CPU 3.00 MS  GPU 0.50 MS", "DRAWS 5  TRIS 49" };
    test_perf_rows(&batch, timed, 4);
    stats.latest.render.stages_requested = true;
    stats.latest.render.stages[PERF_BLOOM] = (perf_stage_t){TEST_MS, true};
    stats.latest.render.stages[PERF_OUTPUT] = (perf_stage_t){TEST_MS / 4, true};
    const char *groups[] = {timed[0], timed[1], timed[2], timed[3],
                            "BLOOM 1.00 OUT 0.25 FX N/A MS"};
    batch.count = 0;
    test_check(perf_build_overlay(&batch, &stats, style) == PERF_OK, "build stage overlay");
    test_perf_rows(&batch, groups, 5);
    batch.capacity = batch.count;
    batch.count = 1;
    test_check(perf_build_overlay(&batch, &stats, style) == PERF_ERR_CAPACITY && batch.count == 1,
               "overlay rolls back all rows");
}

static void test_perf_rows(const hud_batch_t *actual, const char *const *rows, size_t count)
{
    hud_batch_t expected = { .vertices = test_perf_expected, .capacity = TEST_OVERLAY_VERTS };
    hud_text_style_t style = { .pixel_size = 1 };
    for (size_t i = 0; i < count; i++) {
        test_check(hud_append_text(&expected, rows[i], strlen(rows[i]), style) == HUD_OK,
                   "HUD row");
        style.y += 7;
    }
    size_t bytes = actual->count * sizeof(*actual->vertices);
    test_check(actual->count == expected.count &&
               memcmp(actual->vertices, expected.vertices, bytes) == 0, "overlay values");
}
