/* test_shadow.c: checks the light-space volume without a graphics context. */

#include <math.h>

#include "nn3d/shadow.h"
#include "test.h"

/* Exercise every slice corner at arbitrary camera headings, plus scale and grid stability. */
static void test_fit(void);
/* Check small logarithmic splits when the uniform interval is much larger. */
static void test_long_range(void);

static void test_fit(void)
{
    shadow_cfg_t cfg = {
        .cascades = 4, .distance_m = 150, .split_blend = 0.65f, .size_px = 1024
    };
    mat_perspective_t lens = { .near_m = 0.1f, .far_m = 500, .aspect = 1.8f, .fov_y_rad = 1.2f };
    vec3_t sun = vec_make(1, -4, 1);
    mat4_t base = mat_identity();
    shadow_fit_t ref = {0};
    if (!test_check(shadow_fit(&ref, cfg, sun, lens, base) == SHADOW_OK, "fit cascade range"))
        return;
    shadow_fit_t f;
    for (unsigned n = 2; n <= 4; ++n) {
        cfg.cascades = n;
        for (unsigned j = 0; j <= 32; ++j) {
            cfg.split_blend = (float)j / 32;
            mat4_t cam = mat_from_trs(vec_make(-200, 40, 300), vec_make(0.1f * (float)j,
                                      (float)j, -0.5f), vec_make(1, 1, 1));
            if (!test_check(shadow_fit(&f, cfg, sun, lens, cam) == SHADOW_OK, "turning view"))
                return;
            float prev = lens.near_m;
            for (unsigned i = 0; i < n; ++i) {
                const shadow_slice_t *s = &f.slices[i];
                test_check(s->near_m == prev && s->far_m > prev, "ordered cascade splits");
                prev = s->far_m;
                for (unsigned k = 0; k < 8; ++k) {
                    float d = k & 1 ? s->near_m : s->far_m;
                    float y = d * tanf(lens.fov_y_rad * 0.5f);
                    float x = lens.aspect * y;
                    vec3_t local = vec_make(k & 2 ? x : -x, k & 4 ? y : -y, -d);
                    vec3_t uv = mat_mul_point(s->clip, mat_mul_point(cam, local));
                    test_check(fabsf(uv.x) <= 1 && fabsf(uv.y) <= 1 && fabsf(uv.z) <= 1,
                               "frustum corner inside cascade");
                }
            }
            test_check(prev == cfg.distance_m, "exact far coverage");
        }
    }
    cfg.split_blend = 0.65f;
    if (!test_check(shadow_fit(&f, cfg, sun, lens, mat_rotate_y(1)) == SHADOW_OK, "yaw"))
        return;
    for (unsigned i = 0; i < cfg.cascades; ++i) {
        const shadow_slice_t *r = &ref.slices[i];
        test_check(f.slices[i].radius_m == r->radius_m, "fixed extent under rotation");
        shadow_fit_t moved;
        mat4_t shift = mat_translate(vec_make(r->texel_m * 0.8f, 0, 0));
        if (!test_check(shadow_fit(&moved, cfg, sun, lens, shift) == SHADOW_OK, "grid move"))
            return;
        vec3_t p = mat_mul_point(moved.slices[i].clip, r->center);
        float x = p.x * 0.5f * (float)cfg.size_px;
        float y = p.y * 0.5f * (float)cfg.size_px;
        test_check(fabsf(roundf(x) - x) < 0.001f && fabsf(roundf(y) - y) < 0.001f &&
                   fabsf(x) < 1.001f && fabsf(y) < 1.001f, "whole shadow texel shift");
    }
    mat4_t broken = base;
    broken.m[8] = 1;
    broken.m[10] = 0;
    test_check(shadow_fit(&ref, cfg, sun, lens, broken) == SHADOW_ERR_ARG, "invalid camera");
    cfg.size_px = 1;
    test_check(shadow_fit(&ref, cfg, sun, lens, base) == SHADOW_ERR_ARG, "no snapping margin");
    cfg.size_px = 0;
    cfg.cascades = 1;
    test_check(shadow_fit(&ref, cfg, sun, lens, base) == SHADOW_ERR_ARG, "invalid count");
    cfg.cascades = 3;
    cfg.distance_m = 501;
    test_check(shadow_fit(&ref, cfg, sun, lens, base) == SHADOW_ERR_ARG, "beyond camera");
    cfg.distance_m = 150;
    cfg.split_blend = NAN;
    test_check(shadow_fit(&ref, cfg, sun, lens, base) == SHADOW_ERR_ARG, "invalid blend");
    test_check(ref.slices[3].far_m == 150, "failed fit leaves prior output intact");
}


static void test_long_range(void)
{
    shadow_cfg_t cfg = {.cascades = 4, .distance_m = 100000, .split_blend = 1};
    mat_perspective_t lens = {.near_m = 0.1f, .far_m = cfg.distance_m,
                              .aspect = 1, .fov_y_rad = 1};
    shadow_fit_t fit;
    if (!test_check(shadow_fit(&fit, cfg, vec_up(), lens, mat_identity()) == SHADOW_OK,
                    "long logarithmic shadow range"))
        return;
    /* A million-to-one range advances by sqrt(1000) per split. */
    const float epsilon = 1e-6f;
    test_check(fabsf(fit.slices[0].far_m - sqrtf(10)) < epsilon, "near logarithmic split");
    test_check(fabsf(fit.slices[1].far_m - 100) < epsilon, "middle logarithmic split");
    test_check(fit.slices[3].far_m == cfg.distance_m, "exact shadow distance");
}

void test_shadow_run(void)
{
    test_fit();
    test_long_range();
    shadow_cfg_t cfg = { .center = {3, 5, 7}, .radius_m = 2, .strength = 1 };
    vec3_t down = vec_make(0, -4, 0);
    mat4_t clip = mat_identity();
    if (!test_check(shadow_projection(&clip, cfg, down) == SHADOW_OK, "vertical light basis"))
        return;
    test_check(test_near_vec(mat_mul_point(clip, cfg.center), vec_zero()),
               "world centre maps to 0");
    vec3_t far = vec_add(cfg.center, vec_make(0, -2, 0));
    test_check(test_near_vec(mat_mul_point(clip, far), vec_make(0, 0, 1)), "far light plane");
    vec3_t side = mat_mul_dir(clip, vec_make(0, 0, 2));
    test_check(test_near(vec_length(side), 1) && test_near(side.z, 0), "light-space side plane");
    test_check(!shadow_is_valid(cfg, vec_zero()), "light needs a direction");
    cfg.bias = NAN;
    test_check(shadow_projection(&clip, cfg, down) == SHADOW_ERR_ARG, "reject nonfinite bias");
    cfg.bias = 0;
    cfg.radius_m = 0;
    test_check(!shadow_is_valid(cfg, down), "shadow cube needs positive extent");
}
