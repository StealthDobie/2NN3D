/* test_reflection.c: checks mirror reuse decisions without a graphics context. */

#include <math.h>

#include "nn3d/reflection.h"
#include "test.h"

enum {
    TEST_REFLECTION_WIDTH_PX = 640,
    TEST_REFLECTION_HEIGHT_PX = 360,
    TEST_REFLECTION_FRAMES = 45
};
static const float TEST_REFLECTION_YAW_RAD = 0.036f;
static const float TEST_REFLECTION_STEP_RAD = 0.014f;
static const float TEST_REFLECTION_JITTER_RAD = 0.0005f;
static const float TEST_REFLECTION_ROLL_RAD = 0.0015f;
static const mat_perspective_t TEST_REFLECTION_LENS = {
    .near_m = 0.1f, .far_m = 250, .fov_y_rad = 1,
    .aspect = (float)TEST_REFLECTION_WIDTH_PX / (float)TEST_REFLECTION_HEIGHT_PX
};

/* Check the names a settings file may supply. */
static void test_reflection_presets(void);

/* Count full renders in a slow pan, keeping the original pose until each refresh. */
static size_t test_reflection_pan(reflection_view_t view, reflection_preset_t preset);

/* Exercise pitch, roll, changing resolution and large rotations. */
static void test_reflection_rotation(reflection_view_t view);

/* Require fresh captures after changes unrelated to viewing angle. */
static void test_reflection_invalidation(reflection_view_t view);

/* Disallow reuse for malformed projection, pose or capture metadata. */
static void test_reflection_invalid(reflection_view_t view);

void test_reflection_run(void)
{
    reflection_view_t view = {
        .camera_world = mat_identity(),
        .width_px = TEST_REFLECTION_WIDTH_PX,
        .height_px = TEST_REFLECTION_HEIGHT_PX
    };
    mat_status_t status = mat_perspective(&view.projection, TEST_REFLECTION_LENS);
    test_check(status == MAT_OK, "reflection lens");
    if (status != MAT_OK)
        return;
    test_check(view.preset == REFLECTION_QUALITY, "reflection defaults to Quality");
    test_check(reflection_can_reuse(&view, &view), "still mirror reuses capture");
    test_reflection_presets();
    test_check(test_reflection_pan(view, REFLECTION_QUALITY) == 23, "Quality accumulates drift");
    test_check(test_reflection_pan(view, REFLECTION_PERFORMANCE) == 15, "Performance pan");
    test_reflection_rotation(view);
    test_reflection_invalidation(view);
    test_reflection_invalid(view);
    view.preset = REFLECTION_ULTRA;
    test_check(!reflection_can_reuse(&view, &view), "Ultra redraws even when still");
}

static void test_reflection_presets(void)
{
    reflection_preset_t preset = REFLECTION_ULTRA;
    reflection_status_t status = reflection_parse_preset(&preset, "quality");
    test_check(status == REFLECTION_OK && preset == REFLECTION_QUALITY, "parse quality");
    test_check(reflection_threshold_px(preset) == 0.35f, "Quality budget in mirror pixels");
    status = reflection_parse_preset(&preset, "performance");
    test_check(status == REFLECTION_OK && preset == REFLECTION_PERFORMANCE, "parse performance");
    test_check(reflection_threshold_px(preset) == 0.75f, "Performance budget in mirror pixels");
    status = reflection_parse_preset(&preset, "ultra");
    test_check(status == REFLECTION_OK && preset == REFLECTION_ULTRA, "parse ultra");
    test_check(reflection_threshold_px(preset) == 0, "Ultra budget");
    status = reflection_parse_preset(&preset, "quality-extra");
    test_check(status == REFLECTION_ERR_ARG && preset == REFLECTION_ULTRA, "reject extra text");
    test_check(reflection_parse_preset(&preset, NULL) == REFLECTION_ERR_ARG, "reject NULL name");
    status = reflection_parse_preset(NULL, "quality");
    test_check(status == REFLECTION_ERR_ARG, "reject NULL output");
}

static size_t test_reflection_pan(reflection_view_t view, reflection_preset_t preset)
{
    view.preset = preset;
    reflection_view_t captured = view;
    size_t draws = 1;
    for (size_t i = 1; i < TEST_REFLECTION_FRAMES; ++i) {
        float angle = TEST_REFLECTION_YAW_RAD * sinf(TEST_REFLECTION_STEP_RAD * (float)i);
        view.camera_world = mat_rotate_y(angle);
        if (!reflection_can_reuse(&captured, &view)) {
            captured = view;
            ++draws;
        }
    }
    return draws;
}

static void test_reflection_rotation(reflection_view_t view)
{
    reflection_view_t current = view;
    current.camera_world = mat_rotate_x(TEST_REFLECTION_JITTER_RAD);
    test_check(reflection_can_reuse(&view, &current), "pitch jitter fits Quality");
    current.camera_world = mat_rotate_z(TEST_REFLECTION_ROLL_RAD);
    test_check(!reflection_can_reuse(&view, &current), "roll moves corners past Quality");
    view.preset = REFLECTION_PERFORMANCE;
    current.preset = REFLECTION_PERFORMANCE;
    test_check(reflection_can_reuse(&view, &current), "same roll fits Performance");
    view.width_px *= 2;
    view.height_px *= 2;
    current.width_px = view.width_px;
    current.height_px = view.height_px;
    test_check(!reflection_can_reuse(&view, &current), "roll covers more pixels at double size");
    current.camera_world = mat_rotate_y(MAT_PI);
    test_check(!reflection_can_reuse(&view, &current), "opposite view requires redraw");
}

static void test_reflection_invalidation(reflection_view_t view)
{
    reflection_view_t current = view;
    current.camera_world = mat_translate(vec_make(0, 0, 0.0001f));
    test_check(!reflection_can_reuse(&view, &current), "translation changes parallax");
    current = view;
    ++current.revision;
    test_check(!reflection_can_reuse(&view, &current), "new content revision");
    current = view;
    current.preset = REFLECTION_PERFORMANCE;
    test_check(!reflection_can_reuse(&view, &current), "new preset");
    current = view;
    ++current.width_px;
    test_check(!reflection_can_reuse(&view, &current), "new mirror size");
    current = view;
    current.height_m = 1;
    test_check(!reflection_can_reuse(&view, &current), "new plane height");
    current = view;
    current.projection.m[0] *= 2;
    test_check(!reflection_can_reuse(&view, &current), "new projection");
}

static void test_reflection_invalid(reflection_view_t view)
{
    test_check(!reflection_can_reuse(NULL, &view), "missing capture");
    test_check(!reflection_can_reuse(&view, NULL), "missing current view");
    reflection_view_t bad = view;
    bad.preset = (reflection_preset_t)-1;
    test_check(!reflection_can_reuse(&bad, &bad), "unknown preset");
    bad = view;
    bad.height_px = 0;
    test_check(!reflection_can_reuse(&bad, &bad), "empty viewport");
    bad = view;
    bad.height_m = INFINITY;
    test_check(!reflection_can_reuse(&bad, &bad), "infinite plane height");
    bad = view;
    bad.camera_world.m[0] = NAN;
    test_check(!reflection_can_reuse(&bad, &bad), "non-finite camera");
    bad.camera_world = mat_translate(vec_make(INFINITY, 0, 0));
    test_check(!reflection_can_reuse(&bad, &bad), "non-finite eye");
    bad.camera_world = mat_scale(vec_make(1, 1, -1));
    test_check(!reflection_can_reuse(&bad, &bad), "improper rotation");
    bad = view;
    bad.projection.m[8] = 1;
    test_check(!reflection_can_reuse(&bad, &bad), "off-centre projection");
    bad.projection = mat_identity();
    test_check(!reflection_can_reuse(&bad, &bad), "missing perspective divide");
}
