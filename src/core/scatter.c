/* scatter.c: bounded jittered lattice, compacted into contiguous nonempty cells. */

#include <float.h>
#include <math.h>

#include "nn3d/scatter.h"

enum { SCATTER_SIDE_LIMIT = 4096, SCATTER_DROP_BITS = 8 };
static const uint32_t SCATTER_MULTIPLIER = UINT32_C(1664525);
static const uint32_t SCATTER_INCREMENT = UINT32_C(1013904223);
static const float SCATTER_UNIT = 1.0f / 16777216.0f;
static const float SCATTER_TURN = 6.28318530718f;
static const double SCATTER_HALF = 0.5;
static const double SCATTER_MARGIN = 2.0 * FLT_EPSILON;

typedef struct {
    size_t side;
    double step, jitter;
    uint32_t state;
} scatter_grid_t;

/* Rejects invalid ranges and missing storage before walking a terrain. */
static bool scatter_valid(const terrain_t *terrain, const scatter_kind_t *kind);

/* Advances a local unsigned generator and returns the high 24 bits in [0,1). */
static float scatter_random(scatter_grid_t *grid);

/* Returns one horizontal coordinate, jittered inside a gap-preserving interval. */
static float scatter_coordinate(scatter_grid_t *grid, size_t index);

/* Tests slope, height and the caller's list of horizontal exclusions. */
static bool scatter_allowed(const terrain_t *terrain, const scatter_kind_t *kind, vec3_t *p);

/* Writes one cell in row order and bounds its accepted origins. */
static bool scatter_cell(scatter_buffer_t *out, const terrain_t *terrain,
                         const scatter_kind_t *kind, scatter_grid_t *grid, size_t x, size_t z);

scatter_status_t scatter_generate(scatter_buffer_t *out, const terrain_t *terrain,
                                  scatter_kind_t kind)
{
    if (out == NULL)
        return SCATTER_ERR_ARG;
    out->count = 0;
    out->cell_count = 0;
    if (out->instances == NULL || out->cells == NULL || !scatter_valid(terrain, &kind))
        return SCATTER_ERR_ARG;
    double width = (double)(terrain->grid - 1) * terrain->cell_m;
    double side = floor(width * sqrt(kind.density_m2));
    if (width > FLT_MAX || side > (double)SCATTER_SIDE_LIMIT)
        return SCATTER_ERR_LIMIT;
    if (side < 1)
        return SCATTER_OK;
    double step = width / side;
    if (kind.min_gap_m > step)
        return SCATTER_ERR_ARG;
    /* Adjacent samples differ along at least one axis. Reserve two rounding errors
     * across the whole field in that axis, including at cell boundaries. */
    double jitter = fmax(0, step - kind.min_gap_m - width * SCATTER_MARGIN);
    if (jitter == 0 && side > 1) {
        float last = (float)((SCATTER_HALF - side * SCATTER_HALF) * step);
        for (size_t i = 1; i < (size_t)side; i++) {
            float next = (float)(((double)i + SCATTER_HALF - side * SCATTER_HALF) * step);
            if ((double)next - last < kind.min_gap_m)
                return SCATTER_ERR_ARG;
            last = next;
        }
    }
    scatter_grid_t grid = {(size_t)side, step, jitter, kind.seed};
    scatter_buffer_t result = *out;
    for (size_t z = 0; z < grid.side; z += kind.cell_side) {
        for (size_t x = 0; x < grid.side; x += kind.cell_side) {
            if (!scatter_cell(&result, terrain, &kind, &grid, x, z))
                return SCATTER_ERR_LIMIT;
        }
    }
    *out = result;
    return SCATTER_OK;
}

bool scatter_visible(instance_cell_t cell, mat4_t view_proj, vec3_t eye, float extent_m,
                     float max_distance_m)
{
    if (cell.count == 0)
        return false;
    if (max_distance_m > 0 &&
        vec_length(vec_sub(cell.centre, eye)) > max_distance_m + cell.radius_m)
        return false;
    float radius = cell.radius_m + cell.max_scale * extent_m;
    return mat_is_sphere_visible(mat_mul(view_proj, mat_translate(cell.centre)), radius);
}

static bool scatter_valid(const terrain_t *terrain, const scatter_kind_t *kind)
{
    if (terrain == NULL || terrain->height_m == NULL || terrain->grid < TERRAIN_MIN_GRID ||
        terrain->grid > TERRAIN_MAX_GRID || !(terrain->cell_m > 0) || !isfinite(terrain->cell_m))
        return false;
    if (kind->cell_side == 0 || kind->cell_side > SCATTER_SIDE_LIMIT ||
        !isfinite(kind->density_m2) || kind->density_m2 < 0 ||
        !isfinite(kind->min_gap_m) || kind->min_gap_m < 0 ||
        !isfinite(kind->min_height_m) || !isfinite(kind->max_height_m) ||
        kind->min_height_m > kind->max_height_m ||
        !(kind->min_up >= 0 && kind->min_up <= kind->max_up && kind->max_up <= 1) ||
        !(kind->min_scale > 0 && kind->min_scale <= kind->max_scale) ||
        !isfinite(kind->max_scale) || !isfinite(kind->tint.x) || !isfinite(kind->tint.y) ||
        !isfinite(kind->tint.z) || (kind->exclusion_count > 0 && kind->exclusions == NULL))
        return false;
    for (size_t i = 0; i < kind->exclusion_count; i++) {
        scatter_exclusion_t e = kind->exclusions[i];
        if (!isfinite(e.radius_m) || e.radius_m < 0 || !isfinite(e.point.x) || !isfinite(e.point.z))
            return false;
    }
    return true;
}

static float scatter_random(scatter_grid_t *grid)
{
    grid->state = grid->state * SCATTER_MULTIPLIER + SCATTER_INCREMENT;
    return (float)(grid->state >> SCATTER_DROP_BITS) * SCATTER_UNIT;
}

static float scatter_coordinate(scatter_grid_t *grid, size_t index)
{
    double centre = (double)index + SCATTER_HALF - (double)grid->side * SCATTER_HALF;
    return (float)(centre * grid->step + (scatter_random(grid) - SCATTER_HALF) * grid->jitter);
}

static bool scatter_allowed(const terrain_t *terrain, const scatter_kind_t *kind, vec3_t *p)
{
    if (terrain_height(terrain, &p->y, p->x, p->z) != TERRAIN_OK ||
        p->y < kind->min_height_m || p->y > kind->max_height_m)
        return false;
    for (size_t i = 0; i < kind->exclusion_count; i++) {
        scatter_exclusion_t e = kind->exclusions[i];
        double dx = (double)p->x - e.point.x, dz = (double)p->z - e.point.z;
        if (dx * dx + dz * dz < (double)e.radius_m * e.radius_m)
            return false;
    }
    vec3_t normal;
    return terrain_normal(terrain, &normal, p->x, p->z) == TERRAIN_OK &&
           normal.y >= kind->min_up && normal.y <= kind->max_up;
}

static bool scatter_cell(scatter_buffer_t *out, const terrain_t *terrain,
                         const scatter_kind_t *kind, scatter_grid_t *grid, size_t x, size_t z)
{
    size_t first = out->count;
    vec3_t low = vec_zero(), high = vec_zero();
    float largest = 0;
    for (size_t j = z; j < z + kind->cell_side && j < grid->side; j++) {
        for (size_t i = x; i < x + kind->cell_side && i < grid->side; i++) {
            vec3_t p = vec_zero();
            p.x = scatter_coordinate(grid, i);
            p.z = scatter_coordinate(grid, j);
            float yaw = scatter_random(grid) * SCATTER_TURN;
            float scale = kind->min_scale + (kind->max_scale - kind->min_scale) *
                          scatter_random(grid);
            if (!scatter_allowed(terrain, kind, &p))
                continue;
            if (out->count >= out->capacity)
                return false;
            if (first == out->count)
                low = high = p;
            low = vec_make(fminf(low.x, p.x), fminf(low.y, p.y), fminf(low.z, p.z));
            high = vec_make(fmaxf(high.x, p.x), fmaxf(high.y, p.y), fmaxf(high.z, p.z));
            largest = fmaxf(largest, scale);
            out->instances[out->count++] = (instance_t){p, yaw, scale, kind->tint};
        }
    }
    if (out->count == first)
        return true;
    if (out->cell_count >= out->cell_capacity)
        return false;
    vec3_t centre = vec_scale(vec_add(low, high), (float)SCATTER_HALF);
    float radius = 0;
    for (size_t i = first; i < out->count; i++)
        radius = fmaxf(radius, vec_length(vec_sub(out->instances[i].position, centre)));
    instance_cell_t cell = {first, out->count - first, centre, radius, largest};
    out->cells[out->cell_count++] = cell;
    return true;
}
