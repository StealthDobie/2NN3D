/* scatter.c: bounded jittered lattice, compacted into contiguous nonempty cells. */

#include <assert.h>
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
    double step;
    double jitter;
    const terrain_t *terrain;
    const scatter_kind_t *kind;
    uint32_t state;
} scatter_grid_t;

/* Track the bounds of the samples admitted to the current cell. */
typedef struct {
    vec3_t low;
    vec3_t high;
    float largest;
    size_t first;
    size_t x;
} scatter_bounds_t;

/* Rejects invalid ranges and missing storage before walking a terrain. */
static bool scatter_valid(const terrain_t *terrain, const scatter_kind_t *kind);

/* Check adjacent rounded centres when the requested gap leaves no room for jitter. */
static bool scatter_fits(const scatter_grid_t *grid);

/* Visit each cell in row order. False signals insufficient output space. */
static bool scatter_fill(scatter_grid_t *grid, scatter_buffer_t *out);

/* Advances a local unsigned generator and returns the high 24 bits in [0,1). */
static float scatter_random(scatter_grid_t *grid);

/* Returns one horizontal coordinate, jittered inside a gap-preserving interval. */
static float scatter_coordinate(scatter_grid_t *grid, size_t index);

/* Tests slope, height and the caller's list of horizontal exclusions. */
static bool scatter_allowed(const terrain_t *terrain, const scatter_kind_t *kind, vec3_t *p);

/* Store a nonempty cell in borrowed output, returning false on capacity exhaustion. */
static bool scatter_cell(scatter_grid_t *grid, scatter_buffer_t *out, size_t x, size_t z);

/* Append one row of this cell. False signals insufficient capacity. */
static bool scatter_row(scatter_grid_t *grid, scatter_buffer_t *out, scatter_bounds_t *bounds,
                        size_t z);

/* Draw one sample before filtering so a changed exclusion cannot move other plants. */
static instance_t scatter_sample(scatter_grid_t *grid, size_t x, size_t z);

/* Admit a sample into this cell. Return false when the instance limit is reached. */
static bool scatter_store(scatter_buffer_t *out, scatter_bounds_t *bounds, instance_t item);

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
    scatter_grid_t grid = {
        .side = (size_t)side, .step = step, .jitter = jitter,
        .terrain = terrain, .kind = &kind, .state = kind.seed
    };
    if (jitter == 0 && !scatter_fits(&grid))
        return SCATTER_ERR_ARG;
    scatter_buffer_t result = *out;
    if (!scatter_fill(&grid, &result))
        return SCATTER_ERR_LIMIT;
    *out = result;
    return SCATTER_OK;
}

bool scatter_visible(const scatter_view_t *view, instance_cell_t cell)
{
    if (view == NULL || cell.count == 0)
        return false;
    float limit = view->max_distance_m + cell.radius_m;
    if (view->max_distance_m > 0 && vec_length(vec_sub(cell.centre, view->eye)) > limit)
        return false;
    float radius = cell.radius_m + cell.max_scale * view->extent_m;
    mat4_t transform = mat_mul(view->view_proj, mat_translate(cell.centre));
    return mat_is_sphere_visible(transform, radius);
}

static bool scatter_valid(const terrain_t *terrain, const scatter_kind_t *kind)
{
    assert(kind != NULL);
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

static bool scatter_fits(const scatter_grid_t *grid)
{
    assert(grid && grid->kind && grid->jitter == 0);
    double offset = SCATTER_HALF - (double)grid->side * SCATTER_HALF;
    float last = (float)(offset * grid->step);
    float gap = grid->kind->min_gap_m;
    for (size_t i = 1; i < grid->side; ++i) {
        float next = (float)(((double)i + offset) * grid->step);
        if ((double)next - last < gap)
            return false;
        last = next;
    }
    return true;
}

static bool scatter_fill(scatter_grid_t *grid, scatter_buffer_t *out)
{
    assert(grid && grid->kind && out);
    size_t span = grid->kind->cell_side;
    size_t across = (grid->side - 1) / span + 1;
    for (size_t i = 0; i < across * across; i++) {
        if (!scatter_cell(grid, out, (i % across) * span, (i / across) * span))
            return false;
    }
    return true;
}

static float scatter_random(scatter_grid_t *grid)
{
    assert(grid != NULL);
    grid->state = grid->state * SCATTER_MULTIPLIER + SCATTER_INCREMENT;
    return (float)(grid->state >> SCATTER_DROP_BITS) * SCATTER_UNIT;
}

static float scatter_coordinate(scatter_grid_t *grid, size_t index)
{
    assert(grid && index < grid->side);
    double centre = (double)index + SCATTER_HALF - (double)grid->side * SCATTER_HALF;
    return (float)(centre * grid->step + (scatter_random(grid) - SCATTER_HALF) * grid->jitter);
}

static bool scatter_allowed(const terrain_t *terrain, const scatter_kind_t *kind, vec3_t *p)
{
    assert(terrain && kind && p);
    if (terrain_surface_height(terrain, &p->y, p->x, p->z) != TERRAIN_OK ||
        !isfinite(p->y) ||
        p->y < kind->min_height_m || p->y > kind->max_height_m)
        return false;
    for (size_t i = 0; i < kind->exclusion_count; i++) {
        scatter_exclusion_t e = kind->exclusions[i];
        double dx = (double)p->x - e.point.x;
        double dz = (double)p->z - e.point.z;
        if (dx * dx + dz * dz < (double)e.radius_m * e.radius_m)
            return false;
    }
    vec3_t normal = vec_zero();
    return terrain_normal(terrain, &normal, p->x, p->z) == TERRAIN_OK &&
           normal.y >= kind->min_up && normal.y <= kind->max_up;
}

static bool scatter_cell(scatter_grid_t *grid, scatter_buffer_t *out, size_t x, size_t z)
{
    assert(grid && grid->kind && out);
    const scatter_kind_t *kind = grid->kind;
    size_t end_z = z + kind->cell_side;
    scatter_bounds_t bounds = { .first = out->count, .x = x };
    for (size_t j = z; j < end_z && j < grid->side; j++) {
        if (!scatter_row(grid, out, &bounds, j))
            return false;
    }
    if (out->count == bounds.first)
        return true;
    if (out->cell_count >= out->cell_capacity)
        return false;
    vec3_t low = vec_scale(bounds.low, (float)SCATTER_HALF);
    vec3_t centre = vec_add(low, vec_scale(bounds.high, (float)SCATTER_HALF));
    float radius = 0;
    for (size_t i = bounds.first; i < out->count; i++) {
        vec3_t offset = vec_sub(out->instances[i].position, centre);
        radius = fmaxf(radius, vec_length(offset));
    }
    out->cells[out->cell_count++] = (instance_cell_t){
        .first = bounds.first, .count = out->count - bounds.first, .centre = centre,
        .radius_m = radius, .max_scale = bounds.largest
    };
    return true;
}

static bool scatter_row(scatter_grid_t *grid, scatter_buffer_t *out, scatter_bounds_t *bounds,
                        size_t z)
{
    assert(grid && out && bounds && z < grid->side);
    const scatter_kind_t *kind = grid->kind;
    size_t end_x = bounds->x + kind->cell_side;
    for (size_t i = bounds->x; i < end_x && i < grid->side; i++) {
        instance_t item = scatter_sample(grid, i, z);
        if (!scatter_allowed(grid->terrain, kind, &item.position))
            continue;
        if (!scatter_store(out, bounds, item))
            return false;
    }
    return true;
}

static instance_t scatter_sample(scatter_grid_t *grid, size_t x, size_t z)
{
    assert(grid && grid->kind);
    const scatter_kind_t *kind = grid->kind;
    instance_t item = { .tint = kind->tint };
    item.position.x = scatter_coordinate(grid, x);
    item.position.z = scatter_coordinate(grid, z);
    item.yaw_rad = scatter_random(grid) * SCATTER_TURN;
    item.scale = kind->min_scale + (kind->max_scale - kind->min_scale) * scatter_random(grid);
    return item;
}

static bool scatter_store(scatter_buffer_t *out, scatter_bounds_t *bounds, instance_t item)
{
    assert(out && bounds && out->count >= bounds->first);
    if (out->count >= out->capacity)
        return false;
    vec3_t p = item.position;
    vec3_t low = out->count == bounds->first ? p : bounds->low;
    vec3_t high = out->count == bounds->first ? p : bounds->high;
    bounds->low = vec_make(fminf(low.x, p.x), fminf(low.y, p.y), fminf(low.z, p.z));
    bounds->high = vec_make(fmaxf(high.x, p.x), fmaxf(high.y, p.y), fmaxf(high.z, p.z));
    bounds->largest = fmaxf(bounds->largest, item.scale);
    out->instances[out->count++] = item;
    return true;
}
