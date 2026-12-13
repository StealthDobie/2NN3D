/* shadow.c: builds fixed or camera-fitted projections for a directional light. */

#include <assert.h>
#include <math.h>
#include <stddef.h>

#include "nn3d/shadow.h"

enum {
    SHADOW_MIN_TILE_PX = 4,
    SHADOW_GUARD_TEXELS = 2
};
static const float SHADOW_ORTHOGONAL_EPS = 0.0001f;
static const float SHADOW_HALF = 0.5f;
static const float SHADOW_DIAMETER = 2.0f;

/* All slices share one light frame, camera pose and squared half-diagonal
 * of the frustum at unit depth. The light and view matrices are inverses. */
typedef struct {
    mat4_t light;
    mat4_t view;
    mat4_t camera;
    float diagonal_sq;
    float pixels;
} shadow_grid_t;

/* True for a representable, finite fixed volume. */
static bool shadow_is_valid_cube(shadow_cfg_t cfg);

/* True for a supported partition of a positive shadow distance. */
static bool shadow_is_valid_partition(shadow_cfg_t cfg);

/* Set up the light frame for a usable light direction. */
static shadow_status_t shadow_prepare_grid(shadow_grid_t *grid, vec3_t light_dir);

/* Set the grid's corner distances from a valid perspective on a rigid camera. */
static shadow_status_t shadow_set_lens(shadow_grid_t *grid, shadow_camera_t camera,
                                       uint32_t size_px);

/* Partition the view range, retaining exact endpoints. */
static void shadow_set_ranges(shadow_fit_t *fit, shadow_cfg_t cfg, float near_m);

/* Reject collapsed intervals and nonrepresentable clip volumes. */
static shadow_status_t shadow_fit_slice(shadow_slice_t *slice, const shadow_grid_t *grid);

/* Find the smallest sphere enclosing a symmetric view slice at the returned depth. */
static float shadow_bound_slice(float *depth, const shadow_slice_t *slice, float diagonal_sq);

/* Check the remaining axes and affine bottom row after the rigid inverse check. */
static bool shadow_is_rigid(mat4_t world);

/* True when every component is finite. */
static bool shadow_is_finite(mat4_t matrix);

uint32_t shadow_tile_size(shadow_cfg_t cfg)
{
    return cfg.size_px ? cfg.size_px : SHADOW_DEFAULT_SIZE;
}

shadow_status_t shadow_fit(shadow_fit_t *out, shadow_cfg_t cfg, vec3_t light_dir,
                           shadow_camera_t camera)
{
    mat_perspective_t lens = camera.lens;
    if (out == NULL || !cfg.cascades || !shadow_is_valid(cfg, light_dir) ||
        cfg.distance_m > lens.far_m)
        return SHADOW_ERR_ARG;
    shadow_grid_t grid = {0};
    shadow_status_t status = shadow_prepare_grid(&grid, light_dir);
    if (status != SHADOW_OK)
        return status;
    status = shadow_set_lens(&grid, camera, shadow_tile_size(cfg));
    if (status != SHADOW_OK)
        return status;
    shadow_fit_t fit = {0};
    shadow_set_ranges(&fit, cfg, lens.near_m);
    for (size_t i = 0; i < cfg.cascades; ++i) {
        status = shadow_fit_slice(&fit.slices[i], &grid);
        if (status != SHADOW_OK)
            return status;
    }
    *out = fit;
    return SHADOW_OK;
}

bool shadow_is_valid(shadow_cfg_t cfg, vec3_t light_dir)
{
    if (!isfinite(cfg.strength) || cfg.strength < 0 || cfg.strength > 1)
        return false;
    if (!isfinite(cfg.bias) || cfg.bias < 0 || cfg.bias > 1)
        return false;
    if (shadow_tile_size(cfg) < SHADOW_MIN_TILE_PX)
        return false;
    vec3_t direction = vec_normalize(light_dir);
    float length_sq = vec_dot(direction, direction);
    if (!isfinite(length_sq) || length_sq <= 0)
        return false;
    return cfg.cascades ? shadow_is_valid_partition(cfg) : shadow_is_valid_cube(cfg);
}

shadow_status_t shadow_projection(mat4_t *out, shadow_cfg_t cfg, vec3_t light_dir)
{
    if (out == NULL || cfg.cascades || !shadow_is_valid(cfg, light_dir))
        return SHADOW_ERR_ARG;
    shadow_grid_t grid = {0};
    shadow_status_t status = shadow_prepare_grid(&grid, light_dir);
    if (status != SHADOW_OK)
        return status;
    float scale = 1 / cfg.radius_m;
    mat4_t projection = mat_scale(vec_make(scale, scale, -scale));
    mat4_t origin = mat_translate(vec_sub(vec_zero(), cfg.center));
    *out = mat_mul(projection, mat_mul(grid.view, origin));
    return SHADOW_OK;
}

static bool shadow_is_valid_cube(shadow_cfg_t cfg)
{
    if (!isfinite(cfg.radius_m) || cfg.radius_m <= 0 || !isfinite(1 / cfg.radius_m))
        return false;
    return isfinite(cfg.center.x) && isfinite(cfg.center.y) && isfinite(cfg.center.z);
}

static bool shadow_is_valid_partition(shadow_cfg_t cfg)
{
    assert(cfg.cascades != 0);
    if (cfg.cascades < SHADOW_MIN_CASCADES || cfg.cascades > SHADOW_MAX_CASCADES)
        return false;
    if (!isfinite(cfg.distance_m) || cfg.distance_m <= 0)
        return false;
    return cfg.split_blend >= 0 && cfg.split_blend <= 1;
}

static shadow_status_t shadow_prepare_grid(shadow_grid_t *grid, vec3_t light_dir)
{
    assert(grid != NULL);
    mat_status_t status = mat_camera_world(&grid->light, vec_zero(), light_dir, vec_up());
    if (status != MAT_OK)
        return SHADOW_ERR_ARG;
    status = mat_rigid_inverse(&grid->view, grid->light);
    return status == MAT_OK ? SHADOW_OK : SHADOW_ERR_ARG;
}

static shadow_status_t shadow_set_lens(shadow_grid_t *grid, shadow_camera_t camera,
                                       uint32_t size_px)
{
    assert(grid != NULL);
    assert(size_px >= SHADOW_MIN_TILE_PX);
    mat_perspective_t lens = camera.lens;
    if (!shadow_is_rigid(camera.world) || lens.fov_y_rad >= MAT_PI)
        return SHADOW_ERR_ARG;
    mat4_t projection = {0};
    mat_status_t status = mat_perspective(&projection, lens);
    if (status != MAT_OK || !shadow_is_finite(projection))
        return SHADOW_ERR_ARG;
    /* Reuse the projection scales instead of evaluating the field of view twice. */
    float scale_x = mat_right(projection).x;
    float scale_y = mat_up_axis(projection).y;
    /* Even with a valid field of view, dividing by a large aspect can round X to zero. */
    if (scale_x == 0)
        return SHADOW_ERR_ARG;
    float half_x = 1 / scale_x;
    float half_y = 1 / scale_y;
    grid->diagonal_sq = half_x * half_x + half_y * half_y;
    grid->camera = camera.world;
    grid->pixels = (float)size_px;
    return SHADOW_OK;
}

static void shadow_set_ranges(shadow_fit_t *fit, shadow_cfg_t cfg, float near_m)
{
    assert(fit != NULL && near_m > 0 && cfg.distance_m > 0);
    assert(cfg.cascades >= SHADOW_MIN_CASCADES && cfg.cascades <= SHADOW_MAX_CASCADES);
    /* Form a geometric progression. Blend the positive contributions directly
     * to retain precision when the uniform interval dwarfs the near plane. */
    double step = ((double)cfg.distance_m - near_m) / cfg.cascades;
    double geometric = near_m;
    double ratio = 1;
    if (cfg.split_blend > 0)
        ratio = pow((double)cfg.distance_m / near_m, 1.0 / cfg.cascades);
    fit->slices[0].near_m = near_m;
    for (uint32_t i = 1; i < cfg.cascades; ++i) {
        double linear = near_m + i * step;
        geometric *= ratio;
        float edge = (float)((1.0 - cfg.split_blend) * linear + cfg.split_blend * geometric);
        fit->slices[i - 1].far_m = edge;
        fit->slices[i].near_m = edge;
    }
    fit->slices[cfg.cascades - 1].far_m = cfg.distance_m;
}

static shadow_status_t shadow_fit_slice(shadow_slice_t *slice, const shadow_grid_t *grid)
{
    assert(slice != NULL && grid != NULL);
    assert(grid->pixels >= (float)SHADOW_MIN_TILE_PX);
    /* This rejects distance at or below the camera near plane as well as
     * individual intervals collapsed by rounding. */
    if (!(slice->far_m > slice->near_m))
        return SHADOW_ERR_ARG;
    float depth = 0;
    float bound = shadow_bound_slice(&depth, slice, grid->diagonal_sq);
    /* Reserve one texel per side. Snapping consumes at most half a texel. */
    float pixels = grid->pixels;
    float radius = bound * (pixels / (pixels - (float)SHADOW_GUARD_TEXELS));
    float texel = SHADOW_DIAMETER * radius / pixels;
    if (!(texel > 0) || !isfinite(texel) || !isfinite(1 / radius))
        return SHADOW_ERR_ARG;
    vec3_t eye = mat_mul_point(grid->camera, vec_make(0, 0, -depth));
    vec3_t center = mat_mul_dir(grid->view, eye);
    center.x = roundf(center.x / texel) * texel;
    center.y = roundf(center.y / texel) * texel;
    /* Light looks along -Z. Keep receivers in the far half of the depth range
     * so even a caster clamped to the near plane remains in front of them. */
    center.z += radius;
    /* The shared light frame has no translation, so its first three columns stay fixed. */
    mat4_t view = mat_replace_translation(grid->view, vec_sub(vec_zero(), center));
    mat4_t scale = mat_scale(vec_make(1 / radius, 1 / radius, -SHADOW_HALF / radius));
    slice->clip = mat_mul(scale, view);
    slice->center = mat_mul_dir(grid->light, center);
    slice->texel_m = texel;
    slice->radius_m = radius;
    if (!shadow_is_finite(slice->clip) || !isfinite(slice->center.x) ||
        !isfinite(slice->center.y) || !isfinite(slice->center.z))
        return SHADOW_ERR_ARG;
    return SHADOW_OK;
}

static float shadow_bound_slice(float *depth, const shadow_slice_t *slice, float diagonal_sq)
{
    assert(depth != NULL && slice != NULL);
    assert(slice->far_m > slice->near_m);
    /* Equate the squared distances to the near and far corners. If the centre
     * would lie beyond far, the far rectangle's circumsphere already suffices. */
    float middle = SHADOW_HALF * (slice->near_m + slice->far_m);
    *depth = fminf(slice->far_m, middle * (1 + diagonal_sq));
    float distance = slice->far_m - *depth;
    return sqrtf(distance * distance + slice->far_m * slice->far_m * diagonal_sq);
}

static bool shadow_is_rigid(mat4_t world)
{
    if (!shadow_is_finite(world))
        return false;
    mat4_t scratch = {0};
    mat_status_t status = mat_rigid_inverse(&scratch, world);
    if (status != MAT_OK ||
        fabsf(vec_dot(mat_forward(world), mat_right(world))) > SHADOW_ORTHOGONAL_EPS ||
        fabsf(vec_dot(mat_forward(world), mat_up_axis(world))) > SHADOW_ORTHOGONAL_EPS)
        return false;
    for (size_t i = MAT_ORDER - 1; i < MAT_FLOATS - 1; i += MAT_ORDER) {
        if (world.m[i] != 0)
            return false;
    }
    return world.m[MAT_FLOATS - 1] == 1;
}

static bool shadow_is_finite(mat4_t matrix)
{
    for (size_t i = 0; i < MAT_FLOATS; ++i) {
        if (!isfinite(matrix.m[i]))
            return false;
    }
    return true;
}
