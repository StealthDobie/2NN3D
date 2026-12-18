/* test_planar.c: geometric invariants and the capture boundary without a device. */

#include <math.h>

#include "nn3d/planar.h"
#include "test.h"

/* Check the cumulative rotation and eye motion limits of an 800 by 600 view. */
static void test_planar_motion(planar_view_t saved);

/* Change one input at a time without moving the eye. */
static void test_planar_invalidations(planar_view_t saved);

void test_planar_run(void)
{
    planar_view_t saved = {
        .surface = {.point = {0, 2, 0}, .normal = {0, 1, 0}, .strength = 1},
        .camera = mat_translate(vec_make(0, 3, 0)),
        .width_px = 800, .height_px = 600
    };
    mat_perspective_t lens = {
        .fov_y_rad = MAT_PI / 2, .aspect = 4.0f / 3.0f, .near_m = 0.1f, .far_m = 100
    };
    if (!test_check(mat_perspective(&saved.projection, lens) == MAT_OK, "planar lens"))
        return;
    mat4_t mirror = planar_reflection(&saved.surface);
    vec3_t eye = mat_translation(saved.camera);
    vec3_t reflected = mat_mul_point(mirror, eye);
    test_check(test_near_vec(reflected, vec_make(0, 1, 0)), "planar offset eye");
    test_check(test_near_vec(mat_mul_point(mirror, reflected), eye), "planar double reflection");
    test_check(test_near_vec(mat_mul_dir(mirror, vec_up()), vec_make(0, -1, 0)),
               "planar reflect direction");
    test_check(planar_needs_capture(NULL, &saved), "planar first capture");
    test_check(!planar_needs_capture(&saved, &saved), "planar steady");
    test_planar_motion(saved);
    test_planar_invalidations(saved);
}

static void test_planar_motion(planar_view_t saved)
{
    /* A roll moves a corner on a 500 px radius. Measure cumulative motion against
     * the original capture, including the region between the two preset limits. */
    planar_view_t now = saved;
    now.camera = mat_mul(saved.camera, mat_rotate_z(0.00068f));
    test_check(!planar_needs_capture(&saved, &now), "quality reuses at 0.34 px");
    now.camera = mat_mul(saved.camera, mat_rotate_z(0.00072f));
    test_check(planar_needs_capture(&saved, &now), "quality refreshes at 0.36 px");
    now.surface.preset = PLANAR_PERFORMANCE;
    now.camera = mat_mul(saved.camera, mat_rotate_z(0.00148f));
    test_check(!planar_needs_capture(&saved, &now), "performance reuses at 0.74 px");
    now.camera = mat_mul(saved.camera, mat_rotate_z(0.00152f));
    test_check(planar_needs_capture(&saved, &now), "performance refreshes at 0.76 px");
    now = saved;
    now.surface.preset = PLANAR_ULTRA;
    test_check(planar_needs_capture(&saved, &now), "ultra refreshes a stationary view");
    now = saved;
    now.camera = mat_mul(saved.camera, mat_rotate_y(MAT_PI));
    test_check(planar_needs_capture(&saved, &now), "rays behind saved eye");
    now = saved;
    now.camera = mat_translate(vec_make(0, 3, 0.0001f));
    test_check(planar_needs_capture(&saved, &now), "translation requires depth");
}

static void test_planar_invalidations(planar_view_t saved)
{
    planar_view_t now = saved;
    now.projection.m[0] *= 1.01f;
    test_check(planar_needs_capture(&saved, &now), "new projection");
    now = saved;
    now.height_px++;
    test_check(planar_needs_capture(&saved, &now), "resized target");
    now = saved;
    now.floating = true;
    test_check(planar_needs_capture(&saved, &now), "changed target format");
    now = saved;
    now.surface.point.y++;
    test_check(planar_needs_capture(&saved, &now), "moved plane");
    now = saved;
    now.surface.node.generation++;
    test_check(planar_needs_capture(&saved, &now), "recycled slot");
    now = saved;
    now.content++;
    test_check(planar_needs_capture(&saved, &now), "changed draw state");
    now = saved;
    now.indirect_revision++;
    test_check(planar_needs_capture(&saved, &now), "changed indirect light");
    now = saved;
    now.surface.revision = UINT64_MAX;
    test_check(planar_needs_capture(&now, &saved), "caller revision rollover");
    now = saved;
    now.surface.normal = vec_zero();
    test_check(!planar_is_valid(&now.surface), "reject degenerate plane");
    now = saved;
    now.surface.point.z = NAN;
    test_check(!planar_is_valid(&now.surface), "reject nonfinite point");
}
