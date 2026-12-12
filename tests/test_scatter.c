/* test_scatter.c: deterministic cells and terrain constraints, without a GL context. */

#include <inttypes.h>
#include <math.h>
#include <stdio.h>

#include "nn3d/scatter.h"
#include "test.h"

enum { TEST_SCATTER_SIDE = 17, TEST_SCATTER_SAMPLES = 256, TEST_SCATTER_CELLS = 16 };

/* Computes FNV-1a over the two packed instance attributes. */
static uint32_t test_scatter_hash(const scatter_buffer_t *buffer);

/* Verifies the geometric constraints independently of the cell construction. */
static void test_scatter_check(const terrain_t *terrain, scatter_kind_t kind,
                               const scatter_buffer_t *out);

/* Checks both culling gates and the expansion for mesh size and wind. */
static void test_scatter_view(void);

void test_scatter_run(void)
{
    terrain_t surface;
    if (!test_check(terrain_init_flat(&surface, TEST_SCATTER_SIDE, 1, 0) == TERRAIN_OK,
                    "scatter surface"))
        return;
    for (size_t i = 0; i < surface.grid * surface.grid; i++) {
        float x = (float)(i % surface.grid);
        surface.height_m[i] = x * x / 32;
    }
    const scatter_exclusion_t holes[] = {{{-2, 20, 0}, 2}, {{2, -4, -3}, 1}};
    scatter_kind_t kind = {
        .seed = 73, .density_m2 = 1, .min_gap_m = 0.36f, .cell_side = 5,
        .min_height_m = 0.25f, .max_height_m = 5, .min_up = 0.82f, .max_up = 0.98f,
        .min_scale = 0.65f, .max_scale = 1.5f, .tint = {0.9f, 1, 0.7f},
        .exclusions = holes, .exclusion_count = 2
    };
    static instance_t samples[TEST_SCATTER_SAMPLES];
    instance_cell_t cells[TEST_SCATTER_CELLS];
    scatter_buffer_t out = {samples, TEST_SCATTER_SAMPLES, 0, cells, TEST_SCATTER_CELLS, 0};
    if (test_check(scatter_generate(&out, &surface, kind) == SCATTER_OK &&
                   out.count > 32 && out.count < 200 && out.cell_count > 1, "filter terrain")) {
        test_scatter_check(&surface, kind, &out);
        uint32_t hash = test_scatter_hash(&out);
        printf("Scatter %zu samples %zu cells hash %08" PRIx32 "\n", out.count,
               out.cell_count, hash);
        test_check(scatter_generate(&out, &surface, kind) == SCATTER_OK &&
                   test_scatter_hash(&out) == hash, "same seed gives the same instance hash");
        kind.seed++;
        test_check(scatter_generate(&out, &surface, kind) == SCATTER_OK &&
                   test_scatter_hash(&out) != hash, "different seed changes scatter");
    }
    out.capacity = 1;
    test_check(scatter_generate(&out, &surface, kind) == SCATTER_ERR_LIMIT &&
               out.count == 0 && out.cell_count == 0, "no partial scatter on short buffer");
    out.capacity = TEST_SCATTER_SAMPLES;
    out.cell_capacity = 1;
    test_check(scatter_generate(&out, &surface, kind) == SCATTER_ERR_LIMIT &&
               out.count == 0 && out.cell_count == 0, "no partial scatter on short cell table");
    out.cell_capacity = TEST_SCATTER_CELLS;
    kind.min_gap_m = 2;
    test_check(scatter_generate(&out, &surface, kind) == SCATTER_ERR_ARG, "infeasible gap");
    kind.min_gap_m = 1;
    test_check(scatter_generate(&out, &surface, kind) == SCATTER_OK, "exact gap");
    kind.density_m2 = 1e10f;
    test_check(scatter_generate(&out, &surface, kind) == SCATTER_ERR_LIMIT, "bounded grid");
    kind.density_m2 = NAN;
    test_check(scatter_generate(&out, &surface, kind) == SCATTER_ERR_ARG, "reject NaN density");
    terrain_deinit(&surface);
    test_scatter_view();
}

static uint32_t test_scatter_hash(const scatter_buffer_t *buffer)
{
    const uint8_t *bytes = (const uint8_t *)buffer->instances;
    uint32_t hash = UINT32_C(2166136261);
    for (size_t i = 0; i < buffer->count * sizeof(instance_t); i++)
        hash = (hash ^ bytes[i]) * UINT32_C(16777619);
    return hash;
}

static void test_scatter_check(const terrain_t *terrain, scatter_kind_t kind,
                               const scatter_buffer_t *out)
{
    size_t next = 0;
    for (size_t i = 0; i < out->cell_count; i++) {
        instance_cell_t cell = out->cells[i];
        if (!test_check(cell.first == next && cell.count && cell.count <= out->count - next,
                        "ascending nonempty cells"))
            return;
        for (size_t j = 0; j < cell.count; j++) {
            instance_t item = out->instances[next++];
            vec3_t p = item.position, normal;
            float h = 0;
            test_check(vec_length(vec_sub(p, cell.centre)) <= cell.radius_m &&
                       item.scale <= cell.max_scale, "cell contains each origin and scale");
            test_check(terrain_height(terrain, &h, p.x, p.z) == TERRAIN_OK && h == p.y &&
                       h >= kind.min_height_m && h <= kind.max_height_m, "altitude limits");
            test_check(terrain_normal(terrain, &normal, p.x, p.z) == TERRAIN_OK &&
                       normal.y >= kind.min_up && normal.y <= kind.max_up, "slope limits");
            for (size_t k = 0; k < kind.exclusion_count; k++) {
                scatter_exclusion_t hole = kind.exclusions[k];
                vec3_t d = vec_sub(p, hole.point);
                test_check(hypotf(d.x, d.z) >= hole.radius_m, "horizontal exclusion");
            }
            for (size_t k = 0; k + 1 < next; k++) {
                vec3_t d = vec_sub(p, out->instances[k].position);
                test_check(hypotf(d.x, d.z) >= kind.min_gap_m, "minimum gap across all cells");
            }
        }
    }
    test_check(next == out->count, "every sample in one cell");
}

static void test_scatter_view(void)
{
    mat4_t view;
    mat_perspective_t lens = {1.57079633f, 1, 0.1f, 100};
    if (!test_check(mat_perspective(&view, lens) == MAT_OK, "cell camera"))
        return;
    instance_cell_t cell = {0, 1, {0, 0, 5}, 1, 2};
    test_check(!scatter_visible(cell, view, vec_zero(), 1, 20), "behind camera");
    cell.centre.z = -22;
    test_check(!scatter_visible(cell, view, vec_zero(), 1, 20) &&
               scatter_visible(cell, view, vec_zero(), 1, 0), "maximum distance and bypass");
    cell.centre.z = -20.5f;
    test_check(scatter_visible(cell, view, vec_zero(), 1, 20), "distance intersects cell");
    cell.centre = vec_make(8, 0, -5);
    test_check(!scatter_visible(cell, view, vec_zero(), 0, 20) &&
               scatter_visible(cell, view, vec_zero(), 1, 20), "scaled wind extent");
}
