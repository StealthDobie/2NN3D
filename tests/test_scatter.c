/* test_scatter.c: deterministic cells and terrain constraints, without a GL context. */

#include <assert.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>

#include "nn3d/scatter.h"
#include "test.h"

enum {
    TEST_SCATTER_SIDE = 17,
    TEST_SCATTER_SAMPLES = 256,
    TEST_SCATTER_CELLS = 16,
    TEST_SCATTER_ROUND_SIDE = 7
};

static const uint32_t TEST_SCATTER_FNV_OFFSET = UINT32_C(2166136261);
static const uint32_t TEST_SCATTER_FNV_PRIME = UINT32_C(16777619);
static const uint32_t TEST_SCATTER_EXPECTED = UINT32_C(0x5b7af053);

/* Each table must reject a capacity exactly one element short of a known good run. */
static void test_scatter_capacity(const scatter_buffer_t *out, const terrain_t *terrain,
                                  scatter_kind_t kind);

/* Edit just one exclusion. The other samples must keep their positions and attributes. */
static void test_scatter_exclusion(scatter_buffer_t *out, const terrain_t *terrain,
                                   scatter_kind_t kind);

/* Regenerate into the same storage, first with the same seed, then a changed seed. */
static void test_scatter_seed(scatter_buffer_t *out, const terrain_t *terrain,
                              scatter_kind_t kind);

/* Confirm a twisted terrain cell uses the rendered diagonal for placement. */
static void test_scatter_triangle(void);

/* A nominally exact gap must still hold after conversion to float coordinates. */
static void test_scatter_rounding(scatter_buffer_t *out);

/* Validate capacity, filtering and nonfinite configuration failures. */
static void test_scatter_limits(scatter_buffer_t *out, const terrain_t *terrain,
                                scatter_kind_t kind);

/* Check bounds and spacing for one cell in the generated batch. */
static void test_scatter_cell(const terrain_t *terrain, scatter_kind_t kind,
                              const scatter_buffer_t *out, instance_cell_t cell);

/* Check one sample against height and slope limits. */
static void test_scatter_surface(const terrain_t *terrain, scatter_kind_t kind, vec3_t p);

/* Check the horizontal distance from excluded points and all preceding samples. */
static void test_scatter_spacing(const scatter_buffer_t *out, scatter_kind_t kind, size_t idx);

/* Computes FNV-1a over the two packed instance attributes. */
static uint32_t test_scatter_hash(const scatter_buffer_t *buffer);

/* Verifies the geometric constraints independently of the cell construction. */
static void test_scatter_check(const terrain_t *terrain, scatter_kind_t kind,
                               const scatter_buffer_t *out);

/* Checks both culling gates and the expansion for mesh size and wind. */
static void test_scatter_view(void);

void test_scatter_run(void)
{
    terrain_t surface = {0};
    terrain_status_t init = terrain_init_flat(&surface, TEST_SCATTER_SIDE, 1, 0);
    if (!test_check(init == TERRAIN_OK, "scatter surface"))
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
    instance_t samples[TEST_SCATTER_SAMPLES] = {0};
    instance_cell_t cells[TEST_SCATTER_CELLS] = {0};
    scatter_buffer_t out = {
        .instances = samples, .capacity = TEST_SCATTER_SAMPLES,
        .cells = cells, .cell_capacity = TEST_SCATTER_CELLS
    };
    scatter_status_t status = scatter_generate(&out, &surface, kind);
    if (test_check(status == SCATTER_OK &&
                   out.count > 32 && out.count < 200 && out.cell_count > 1, "filter terrain")) {
        test_scatter_check(&surface, kind, &out);
        test_scatter_seed(&out, &surface, kind);
        test_scatter_exclusion(&out, &surface, kind);
    }
    test_scatter_limits(&out, &surface, kind);
    test_scatter_triangle();
    test_scatter_rounding(&out);
    terrain_deinit(&surface);
    test_scatter_view();
}

static void test_scatter_capacity(const scatter_buffer_t *out, const terrain_t *terrain,
                                  scatter_kind_t kind)
{
    assert(out && terrain && out->count && out->cell_count);
    scatter_buffer_t limited = *out;
    limited.capacity = out->count - 1;
    scatter_status_t status = scatter_generate(&limited, terrain, kind);
    test_check(status == SCATTER_ERR_LIMIT && !limited.count && !limited.cell_count,
               "one missing instance rejects the whole field");
    limited = *out;
    limited.cell_capacity = out->cell_count - 1;
    status = scatter_generate(&limited, terrain, kind);
    test_check(status == SCATTER_ERR_LIMIT && !limited.count && !limited.cell_count,
               "one missing cell rejects the whole field");
}

static void test_scatter_exclusion(scatter_buffer_t *out, const terrain_t *terrain,
                                   scatter_kind_t kind)
{
    assert(out && terrain);
    kind.exclusion_count = 0;
    scatter_status_t status = scatter_generate(out, terrain, kind);
    if (!test_check(status == SCATTER_OK && out->count > 1, "unmasked scatter"))
        return;
    size_t remaining = out->count - 1;
    scatter_exclusion_t hole = {.point = out->instances[0].position, .radius_m = 0.1f};
    scatter_buffer_t tail = {.instances = out->instances + 1, .count = remaining};
    uint32_t expected = test_scatter_hash(&tail);
    kind.exclusions = &hole;
    kind.exclusion_count = 1;
    status = scatter_generate(out, terrain, kind);
    test_check(status == SCATTER_OK && out->count == remaining &&
               test_scatter_hash(out) == expected, "excluding the first tuft keeps later draws");
}

static void test_scatter_seed(scatter_buffer_t *out, const terrain_t *terrain,
                              scatter_kind_t kind)
{
    assert(out && terrain);
    uint32_t hash = test_scatter_hash(out);
    test_check(hash == TEST_SCATTER_EXPECTED, "seeded placement and cell order");
    printf("Scatter %zu samples %zu cells hash %08" PRIx32 "\n", out->count,
           out->cell_count, hash);
    scatter_status_t status = scatter_generate(out, terrain, kind);
    test_check(status == SCATTER_OK && test_scatter_hash(out) == hash,
               "same seed gives the same instance hash");
    if (status == SCATTER_OK && out->count && out->cell_count)
        test_scatter_capacity(out, terrain, kind);
    kind.seed++;
    status = scatter_generate(out, terrain, kind);
    test_check(status == SCATTER_OK && test_scatter_hash(out) != hash,
               "different seed changes scatter");
}

static void test_scatter_triangle(void)
{
    float corners[] = {1, 0, 0, 1};
    terrain_t terrain = { .height_m = corners, .grid = 2, .cell_m = 1 };
    instance_t item = {0};
    instance_cell_t cell = {0};
    scatter_buffer_t out = {
        .instances = &item, .capacity = 1, .cells = &cell, .cell_capacity = 1
    };
    scatter_kind_t kind = {
        .min_height_m = 1, .max_height_m = 1, .density_m2 = 1, .min_gap_m = 1,
        .cell_side = 1, .max_up = 1, .min_scale = 1, .max_scale = 1
    };
    scatter_status_t status = scatter_generate(&out, &terrain, kind);
    test_check(status == SCATTER_OK && out.count == 1 &&
               test_near_vec(item.position, vec_up()),
               "mesh diagonal is at one metre, above the bilinear half metre");
    kind.min_height_m = 0;
    kind.max_height_m = 0.5f;
    status = scatter_generate(&out, &terrain, kind);
    test_check(status == SCATTER_OK && !out.count && !out.cell_count, "above height ceiling");
    kind.min_height_m = 2;
    kind.max_height_m = 3;
    status = scatter_generate(&out, &terrain, kind);
    test_check(status == SCATTER_OK && !out.count && !out.cell_count, "below height floor");
}

static void test_scatter_rounding(scatter_buffer_t *out)
{
    assert(out != NULL);
    float heights[TEST_SCATTER_ROUND_SIDE * TEST_SCATTER_ROUND_SIDE] = {0};
    terrain_t terrain = {.height_m = heights, .grid = TEST_SCATTER_ROUND_SIDE, .cell_m = 0.1f};
    scatter_kind_t kind = {
        .cell_side = 1, .density_m2 = 100, .min_gap_m = terrain.cell_m, .max_up = 1,
        .min_scale = 1, .max_scale = 1
    };
    /* The first two centres round to -0.25 and -0.150000006. */
    scatter_status_t status = scatter_generate(out, &terrain, kind);
    test_check(status == SCATTER_ERR_ARG, "rounded centres cannot honour the exact gap");
}

static void test_scatter_limits(scatter_buffer_t *out, const terrain_t *terrain,
                                scatter_kind_t kind)
{
    assert(out && terrain);
    scatter_kind_t bad = kind;
    bad.min_height_m = kind.max_height_m + 1;
    test_check(scatter_generate(out, terrain, bad) == SCATTER_ERR_ARG, "inverted height range");
    bad = kind;
    bad.min_scale = 0;
    test_check(scatter_generate(out, terrain, bad) == SCATTER_ERR_ARG, "zero minimum scale");
    bad = kind;
    bad.max_scale = INFINITY;
    test_check(scatter_generate(out, terrain, bad) == SCATTER_ERR_ARG, "infinite maximum scale");
    bad = kind;
    bad.density_m2 = -1;
    test_check(scatter_generate(out, terrain, bad) == SCATTER_ERR_ARG, "negative density");
    kind.min_gap_m = 2;
    test_check(scatter_generate(out, terrain, kind) == SCATTER_ERR_ARG, "infeasible gap");
    kind.min_gap_m = 1;
    test_check(scatter_generate(out, terrain, kind) == SCATTER_OK, "exact gap");
    kind.density_m2 = 1e10f;
    test_check(scatter_generate(out, terrain, kind) == SCATTER_ERR_LIMIT, "bounded grid");
    kind.density_m2 = NAN;
    test_check(scatter_generate(out, terrain, kind) == SCATTER_ERR_ARG, "reject NaN density");
    kind.density_m2 = 1;
    kind.exclusion_count = SIZE_MAX;
    test_check(scatter_generate(out, terrain, kind) == SCATTER_ERR_ARG,
               "reject overflowing exclusion span");
}

static uint32_t test_scatter_hash(const scatter_buffer_t *buffer)
{
    const uint8_t *bytes = (const uint8_t *)buffer->instances;
    uint32_t hash = TEST_SCATTER_FNV_OFFSET;
    for (size_t i = 0; i < buffer->count * sizeof(instance_t); i++)
        hash = (hash ^ bytes[i]) * TEST_SCATTER_FNV_PRIME;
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
        test_scatter_cell(terrain, kind, out, cell);
        next += cell.count;
    }
    test_check(next == out->count, "every sample in one cell");
}

static void test_scatter_cell(const terrain_t *terrain, scatter_kind_t kind,
                              const scatter_buffer_t *out, instance_cell_t cell)
{
    float left_m = 0;
    float right_m = 0;
    for (size_t i = cell.first; i < cell.first + cell.count; i++) {
        instance_t item = out->instances[i];
        vec3_t offset = vec_sub(item.position, cell.centre);
        left_m = fmaxf(left_m, -offset.x);
        right_m = fmaxf(right_m, offset.x);
        test_check(vec_length(offset) <= cell.radius_m && item.scale <= cell.max_scale &&
                   item.scale >= kind.min_scale && item.scale <= kind.max_scale,
                   "cell contains each origin and scale");
        test_scatter_surface(terrain, kind, item.position);
        test_scatter_spacing(out, kind, i);
    }
    test_check(test_near(left_m, right_m), "cell centre bisects the sampled X span");
}

static void test_scatter_surface(const terrain_t *terrain, scatter_kind_t kind, vec3_t p)
{
    vec3_t normal = vec_zero();
    float h = 0;
    test_check(terrain_surface_height(terrain, &h, p.x, p.z) == TERRAIN_OK && h == p.y &&
               h >= kind.min_height_m && h <= kind.max_height_m, "altitude limits");
    test_check(terrain_normal(terrain, &normal, p.x, p.z) == TERRAIN_OK &&
               normal.y >= kind.min_up && normal.y <= kind.max_up, "slope limits");
}

static void test_scatter_spacing(const scatter_buffer_t *out, scatter_kind_t kind, size_t idx)
{
    vec3_t p = out->instances[idx].position;
    for (size_t k = 0; k < kind.exclusion_count; k++) {
        scatter_exclusion_t hole = kind.exclusions[k];
        vec3_t d = vec_sub(p, hole.point);
        test_check(hypotf(d.x, d.z) >= hole.radius_m, "horizontal exclusion");
    }
    for (size_t k = 0; k < idx; k++) {
        vec3_t d = vec_sub(p, out->instances[k].position);
        test_check(hypotf(d.x, d.z) >= kind.min_gap_m, "minimum gap across all cells");
    }
}

static void test_scatter_view(void)
{
    scatter_view_t view = { .extent_m = 1, .max_distance_m = 20 };
    mat_perspective_t lens = {1.57079633f, 1, 0.1f, 100};
    mat_status_t projected = mat_perspective(&view.view_proj, lens);
    if (!test_check(projected == MAT_OK, "cell camera"))
        return;
    instance_cell_t cell = { .count = 1, .centre = {0, 0, 5}, .radius_m = 1, .max_scale = 2 };
    test_check(!scatter_is_visible(&view, cell), "behind camera");
    cell.centre.z = -22;
    test_check(!scatter_is_visible(&view, cell), "maximum distance");
    view.max_distance_m = 0;
    test_check(scatter_is_visible(&view, cell), "distance bypass");
    view.max_distance_m = 20;
    cell.centre.z = -(view.max_distance_m + cell.radius_m);
    test_check(scatter_is_visible(&view, cell), "cell tangent to maximum distance stays visible");
    cell.centre.z = -20.5f;
    test_check(scatter_is_visible(&view, cell), "distance intersects cell");
    cell.count = 0;
    test_check(!scatter_is_visible(&view, cell), "empty cell inside view");
    cell.count = 1;
    cell.centre = vec_make(8, 0, -5);
    test_check(scatter_is_visible(&view, cell), "scaled wind extent");
    view.extent_m = 0;
    test_check(!scatter_is_visible(&view, cell), "extent is needed at the edge of the frustum");
    view.eye = vec_make(8, 0, 0);
    view.view_proj = mat_mul(view.view_proj, mat_translate(vec_make(-8, 0, 0)));
    test_check(scatter_is_visible(&view, cell), "translated camera centres the cell");
    view.max_distance_m = 0;
    cell.centre.z = -102;
    test_check(!scatter_is_visible(&view, cell), "beyond projection far plane");
    cell.centre.z = -100.5f;
    test_check(scatter_is_visible(&view, cell), "intersects projection far plane");
}
