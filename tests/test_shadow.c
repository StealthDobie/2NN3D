/* test_shadow.c: checks the light-space volume without a graphics context. */

#include <math.h>

#include "nn3d/shadow.h"
#include "test.h"

void test_shadow_run(void)
{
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
