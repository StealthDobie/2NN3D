/* reflection.c: bounds mirror capture drift under rotation of a fixed camera. */

#include <assert.h>
#include <math.h>
#include <stddef.h>
#include <string.h>

#include "nn3d/reflection.h"

enum {
    REFLECTION_PRESET_COUNT = REFLECTION_ULTRA + 1,
    REFLECTION_FOCAL_X = 0,
    REFLECTION_FOCAL_Y = 5,
    REFLECTION_DEPTH_SCALE = 10,
    REFLECTION_DIVISOR = 11,
    REFLECTION_DEPTH_OFFSET = 14
};

static const float REFLECTION_AXIS_EPSILON = 0.0001f;
static const float REFLECTION_HALF = 0.5f;

static const struct {
    const char *name;
    float threshold_px;
} REFLECTION_PRESETS[REFLECTION_PRESET_COUNT] = {
    [REFLECTION_QUALITY] = {.name = "quality", .threshold_px = 0.35f},
    [REFLECTION_PERFORMANCE] = {.name = "performance", .threshold_px = 0.75f},
    [REFLECTION_ULTRA] = {.name = "ultra", .threshold_px = 0}
};

/* Compare inputs that must stay fixed between two non-NULL views. */
static bool reflection_has_same_capture(const reflection_view_t *captured,
                                        const reflection_view_t *current);

/* Require a centred perspective in the engine's column-major layout. */
static bool reflection_is_perspective(mat4_t projection);

/* Require a right-handed rigid camera basis with an affine bottom row. */
static bool reflection_is_camera(mat4_t world);

/* Bound the screen displacement of every ray from the current frame into the capture. */
static bool reflection_is_within_budget(const reflection_view_t *captured,
                                        const reflection_view_t *current, float limit_px);

bool reflection_is_valid_preset(reflection_preset_t preset)
{
    return (size_t)preset < REFLECTION_PRESET_COUNT;
}

float reflection_threshold_px(reflection_preset_t preset)
{
    return reflection_is_valid_preset(preset) ? REFLECTION_PRESETS[preset].threshold_px : 0;
}

reflection_status_t reflection_parse_preset(reflection_preset_t *out, const char *name)
{
    if (!out || !name)
        return REFLECTION_ERR_ARG;
    for (size_t i = 0; i < REFLECTION_PRESET_COUNT; ++i) {
        if (strcmp(name, REFLECTION_PRESETS[i].name) == 0) {
            *out = (reflection_preset_t)i;
            return REFLECTION_OK;
        }
    }
    return REFLECTION_ERR_ARG;
}

bool reflection_can_reuse(const reflection_view_t *captured, const reflection_view_t *current)
{
    if (!captured || !current)
        return false;
    float limit_px = reflection_threshold_px(current->preset);
    if (limit_px <= 0 || !reflection_has_same_capture(captured, current))
        return false;
    if (!reflection_is_perspective(current->projection))
        return false;
    if (!reflection_is_camera(captured->camera_world) ||
        !reflection_is_camera(current->camera_world))
        return false;
    return reflection_is_within_budget(captured, current, limit_px);
}

static bool reflection_has_same_capture(const reflection_view_t *captured,
                                        const reflection_view_t *current)
{
    assert(captured && current);
    if (current->width_px <= 0 || current->height_px <= 0 || !isfinite(current->height_m))
        return false;
    if (current->preset != captured->preset || current->revision != captured->revision ||
        current->width_px != captured->width_px || current->height_px != captured->height_px ||
        current->height_m != captured->height_m)
        return false;
    if (memcmp(current->projection.m, captured->projection.m, sizeof current->projection.m))
        return false;
    vec3_t previous = mat_translation(captured->camera_world);
    vec3_t eye = mat_translation(current->camera_world);
    return isfinite(eye.x) && isfinite(eye.y) && isfinite(eye.z) &&
           eye.x == previous.x && eye.y == previous.y && eye.z == previous.z;
}

static bool reflection_is_perspective(mat4_t projection)
{
    const float *m = projection.m;
    for (size_t i = 0; i < MAT_FLOATS; ++i) {
        if (!isfinite(m[i]))
            return false;
        if (i != REFLECTION_FOCAL_X && i != REFLECTION_FOCAL_Y && i != REFLECTION_DEPTH_SCALE &&
            i != REFLECTION_DIVISOR && i != REFLECTION_DEPTH_OFFSET && m[i] != 0)
            return false;
    }
    return m[REFLECTION_FOCAL_X] > 0 && m[REFLECTION_FOCAL_Y] > 0 &&
           m[REFLECTION_DEPTH_SCALE] <= -1 && m[REFLECTION_DIVISOR] == -1 &&
           m[REFLECTION_DEPTH_OFFSET] < 0;
}

static bool reflection_is_camera(mat4_t world)
{
    for (size_t i = MAT_ORDER - 1; i < MAT_FLOATS - 1; i += MAT_ORDER) {
        if (world.m[i] != 0)
            return false;
    }
    vec3_t right = mat_right(world);
    vec3_t up = mat_up_axis(world);
    return world.m[MAT_FLOATS - 1] == 1 &&
           fabsf(vec_dot(right, right) - 1) <= REFLECTION_AXIS_EPSILON &&
           fabsf(vec_dot(up, up) - 1) <= REFLECTION_AXIS_EPSILON &&
           fabsf(vec_dot(right, up)) <= REFLECTION_AXIS_EPSILON &&
           vec_near(vec_cross(up, right), mat_forward(world), REFLECTION_AXIS_EPSILON);
}

static bool reflection_is_within_budget(const reflection_view_t *captured,
                                        const reflection_view_t *current, float limit_px)
{
    assert(captured && current);
    assert(limit_px > 0);
    /* Cancel the common eye position first to avoid precision loss far from the origin. */
    mat4_t origin = mat_replace_translation(captured->camera_world, vec_zero());
    mat4_t view = {0};
    mat_status_t status = mat_rigid_inverse(&view, origin);
    if (status != MAT_OK)
        return false;
    vec3_t right = mat_mul_dir(view, mat_right(current->camera_world));
    vec3_t up = mat_mul_dir(view, mat_up_axis(current->camera_world));
    vec3_t forward = mat_mul_dir(view, mat_forward(current->camera_world));
    float focal_x = current->projection.m[REFLECTION_FOCAL_X];
    float focal_y = current->projection.m[REFLECTION_FOCAL_Y];

    /* A current ray is forward + x*right/focal_x + y*up/focal_y in capture space.
     * For x,y in [-1,1], bound its perspective divisor away from zero. Subtract
     * the original coordinates before bounding each displacement numerator. */
    float spread = fabsf(right.z) / focal_x + fabsf(up.z) / focal_y;
    float depth = -forward.z;
    if (depth <= spread)
        return false;
    float shift_x = focal_x * (fabsf(up.x) / focal_y + fabsf(forward.x));
    float shift_y = focal_y * (fabsf(right.y) / focal_x + fabsf(forward.y));
    float drift_x = fabsf(right.x - depth) + shift_x + spread;
    float drift_y = fabsf(up.y - depth) + shift_y + spread;
    float dx = drift_x * (float)current->width_px * REFLECTION_HALF;
    float dy = drift_y * (float)current->height_px * REFLECTION_HALF;
    return hypotf(dx, dy) <= limit_px * (depth - spread);
}
