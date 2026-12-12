/* shadow.c: builds the world-to-clip projection for a directional light. */

#include <math.h>

#include "nn3d/shadow.h"

enum { MIN_TILE = 4, GUARD_TEXELS = 2 };
static const float ORTHOGONAL_EPS = 0.0001f;
static const float PI = 3.141592654f;
static const float HALF = 0.5f;
static const float DIAMETER = 2.0f;

/* Bound a symmetric frustum slice and place it on the light's pixel grid. */
static bool fit_slice(shadow_slice_t *s, mat4_t camera, mat4_t light, mat4_t view,
                      float diagonal_sq, float pixels);
/* Reject a nonfinite intermediate before publishing the resulting matrices. */
static bool finite_matrix(mat4_t matrix);

bool shadow_is_valid(shadow_cfg_t cfg, vec3_t light_dir)
{
    if (!isfinite(cfg.strength) || cfg.strength < 0 || cfg.strength > 1)
        return false;
    if (!isfinite(cfg.bias) || cfg.bias < 0 || cfg.bias > 1)
        return false;
    if (cfg.size_px && cfg.size_px < MIN_TILE)
        return false;
    if (cfg.cascades) {
        if (cfg.cascades < SHADOW_MIN_CASCADES || cfg.cascades > SHADOW_MAX_CASCADES ||
            !isfinite(cfg.distance_m) || cfg.distance_m <= 0 ||
            !isfinite(cfg.split_blend) || cfg.split_blend < 0 || cfg.split_blend > 1)
            return false;
    } else {
        if (!isfinite(cfg.radius_m) || cfg.radius_m <= 0 || !isfinite(1 / cfg.radius_m))
            return false;
        if (!isfinite(cfg.center.x) || !isfinite(cfg.center.y) || !isfinite(cfg.center.z))
            return false;
    }
    float length = vec_length(light_dir);
    return isfinite(length) && vec_length(vec_normalize(light_dir)) > 0;
}

shadow_status_t shadow_projection(mat4_t *out, shadow_cfg_t cfg, vec3_t light_dir)
{
    if (out == NULL || cfg.cascades || !shadow_is_valid(cfg, light_dir))
        return SHADOW_ERR_ARG;
    mat4_t basis = mat_identity();
    if (mat_camera_world(&basis, vec_zero(), light_dir, vec_up()) != MAT_OK)
        return SHADOW_ERR_ARG;
    mat4_t view = mat_identity();
    if (mat_rigid_inverse(&view, basis) != MAT_OK)
        return SHADOW_ERR_ARG;
    float scale = 1 / cfg.radius_m;
    mat4_t projection = mat_scale(vec_make(scale, scale, -scale));
    *out = mat_mul(projection, mat_mul(view, mat_translate(vec_scale(cfg.center, -1))));
    return SHADOW_OK;
}

static bool finite_matrix(mat4_t matrix)
{
    for (unsigned i = 0; i < MAT_FLOATS; ++i) {
        if (!isfinite(matrix.m[i]))
            return false;
    }
    return true;
}

static bool fit_slice(shadow_slice_t *s, mat4_t camera, mat4_t light, mat4_t view,
                      float diagonal_sq, float pixels)
{
    /* Equate the squared distances to the near and far corners. If the centre
     * would lie beyond far, the far rectangle's circumsphere already suffices. */
    float middle = HALF * (s->near_m + s->far_m);
    float depth = fminf(s->far_m, middle * (1 + diagonal_sq));
    float dz = s->far_m - depth;
    float bound = sqrtf(dz * dz + s->far_m * s->far_m * diagonal_sq);
    /* Reserve a texel on either side. Snapping consumes at most half a texel. */
    float radius = bound * (pixels / (pixels - (float)GUARD_TEXELS));
    float texel = DIAMETER * radius / pixels;
    if (!(texel > 0) || !isfinite(texel) || !isfinite(1 / radius))
        return false;
    vec3_t eye = mat_mul_point(camera, vec_make(0, 0, -depth));
    vec3_t center = mat_mul_dir(view, eye);
    center.x = roundf(center.x / texel) * texel;
    center.y = roundf(center.y / texel) * texel;
    /* Light looks along -Z. Extend only the caster side of the receiver cube. */
    center.z += radius;
    mat4_t origin = mat_translate(vec_scale(center, -1));
    mat4_t scale = mat_scale(vec_make(1 / radius, 1 / radius, -HALF / radius));
    s->clip = mat_mul(scale, mat_mul(origin, view));
    s->center = mat_mul_dir(light, center);
    s->texel_m = texel;
    s->radius_m = radius;
    return finite_matrix(s->clip) && isfinite(s->center.x) && isfinite(s->center.y) &&
           isfinite(s->center.z);
}

shadow_status_t shadow_fit(shadow_fit_t *out, shadow_cfg_t cfg, vec3_t light_dir,
                           mat_perspective_t lens, mat4_t camera)
{
    mat4_t light, view, scratch;
    if (!out || !cfg.cascades || !shadow_is_valid(cfg, light_dir) || !finite_matrix(camera) ||
        mat_rigid_inverse(&scratch, camera) != MAT_OK ||
        fabsf(vec_dot(mat_forward(camera), mat_right(camera))) > ORTHOGONAL_EPS ||
        fabsf(vec_dot(mat_forward(camera), mat_up_axis(camera))) > ORTHOGONAL_EPS ||
        !isfinite(lens.aspect) || !(lens.fov_y_rad < PI) ||
        !isfinite(lens.far_m) || mat_perspective(&scratch, lens) != MAT_OK ||
        !finite_matrix(scratch) || !(cfg.distance_m > lens.near_m) ||
        cfg.distance_m > lens.far_m ||
        mat_camera_world(&light, vec_zero(), light_dir, vec_up()) != MAT_OK ||
        mat_rigid_inverse(&view, light) != MAT_OK)
        return SHADOW_ERR_ARG;

    float pixels = (float)(cfg.size_px ? cfg.size_px : SHADOW_DEFAULT_SIZE);
    float half_y = tanf(lens.fov_y_rad * HALF);
    float diagonal_sq = half_y * half_y * (1 + lens.aspect * lens.aspect);
    /* Logarithmic splits form a geometric progression. Compute the ratio once.
     * Blend the two positive contributions without subtracting the larger span. */
    double step = ((double)cfg.distance_m - lens.near_m) / cfg.cascades;
    double geometric = lens.near_m;
    double ratio = 1;
    if (cfg.split_blend > 0)
        ratio = pow((double)cfg.distance_m / lens.near_m, 1.0 / cfg.cascades);
    float start = lens.near_m;
    shadow_fit_t fit = {0};
    for (unsigned i = 0; i < cfg.cascades; ++i) {
        float end = cfg.distance_m;
        if (i + 1 < cfg.cascades) {
            double linear = lens.near_m + (i + 1) * step;
            geometric *= ratio;
            end = (float)((1.0 - cfg.split_blend) * linear + cfg.split_blend * geometric);
        }
        shadow_slice_t *s = &fit.slices[i];
        s->near_m = start;
        s->far_m = end;
        if (!(end > start) || !fit_slice(s, camera, light, view, diagonal_sq, pixels))
            return SHADOW_ERR_ARG;
        start = end;
    }
    *out = fit;
    return SHADOW_OK;
}
