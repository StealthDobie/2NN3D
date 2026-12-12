/* test_light.c: photometry, cone limits and stable per-mesh selection. */

#include <float.h>
#include <math.h>

#include "nn3d/light.h"
#include "test.h"

enum { LIGHT_TEST_COUNT = LIGHTS_PER_DRAW + 3, LIGHT_TEST_STEPS = 4096 };
static const float LIGHT_TAPER_LIMIT = 1e-6f;

/* Verify the range taper, inverse square, singularity cap and invalid input. */
static void test_light_window(void);

/* Verify spot orientation and angular boundaries. */
static void test_light_spot(void);

/* Select a stable nearest subset across the capacity boundary and transformed bounds. */
static void test_light_selection(void);

/* Check scaled parent transforms and the precision of touching sphere tests. */
static void test_light_bounds(void);

/* Stable ties at capacity must still yield immediately to a closer light. */
static void test_light_ties(void);

void test_light_run(void)
{
    test_light_window();
    test_light_spot();
    test_light_selection();
    test_light_bounds();
    test_light_ties();
}

static void test_light_window(void)
{
    float near = light_attenuation(1, 100);
    float far = light_attenuation(2, 100);
    test_check(test_near(near, 1) && test_near(near / far, 4), "inverse square");
    float last = light_attenuation(0, 1);
    bool monotone = isfinite(last) && last > near;
    for (int i = 1; i <= LIGHT_TEST_STEPS; i++) {
        float current = light_attenuation((float)i / (float)LIGHT_TEST_STEPS, 1);
        monotone = monotone && current <= last && current >= 0;
        last = current;
    }
    test_check(monotone && last == 0 && light_attenuation(2, 1) == 0, "range cutoff");
    test_check(light_attenuation(0.9999f, 1) < LIGHT_TAPER_LIMIT, "smooth at cutoff");
    test_check(light_attenuation(-1, 1) == 0 && light_attenuation(1, 0) == 0 &&
               light_attenuation(NAN, 1) == 0, "invalid light distances");
}

static void test_light_spot(void)
{
    light_t light = {.range_m = 1};
    test_check(light_is_valid(&light) && light_cone(&light, -1) == 1, "omnidirectional");
    light.type = LIGHT_SPOT;
    light.inner_rad = 0.2f;
    light.outer_rad = 0.6f;
    test_check(!light_is_valid(&light), "spot requires direction");
    light.direction = vec_up();
    float inner = cosf(light.inner_rad);
    float outer = cosf(light.outer_rad);
    test_check(light_is_valid(&light) && light_cone(&light, inner) == 1 &&
               light_cone(&light, 1) == 1, "spot core");
    test_check(light_cone(&light, outer) == 0 && light_cone(&light, -1) == 0,
               "outside spot");
    test_check(test_near(light_cone(&light, (inner + outer) * 0.5f), 0.5f), "fade midpoint");
    light.outer_rad = light.inner_rad;
    test_check(!light_is_valid(&light), "zero cone width");
    light.type = LIGHT_POINT;
    light.color.y = -1;
    test_check(!light_is_valid(&light), "negative light colour");
    light.color.y = 1;
    light.color.y = 2;
    light.intensity = FLT_MAX;
    test_check(!light_is_valid(&light), "scaled colour outside the uniform range");
    light.color.y = 1;
    test_check(light_is_valid(&light), "largest finite radiance");
    light.position.x = NAN;
    test_check(!light_is_valid(&light), "nonfinite light");
}

static void test_light_selection(void)
{
    size_t out[LIGHTS_PER_DRAW] = {0};
    light_t lights[LIGHT_TEST_COUNT];
    for (size_t i = 0; i < LIGHT_TEST_COUNT; i++) {
        lights[i] = (light_t){.range_m = LIGHT_TEST_COUNT};
        lights[i].position.x = (float)(LIGHT_TEST_COUNT - i);
    }
    lights[LIGHT_TEST_COUNT - 1].range_m = 0.5f;
    light_list_t list = {.lights = lights, .count = LIGHT_TEST_COUNT};
    size_t n = light_select(out, list, mat_identity(), 0);
    bool ordered = n == LIGHTS_PER_DRAW;
    for (size_t i = 0; i < n; i++)
        ordered = ordered && out[i] == LIGHT_TEST_COUNT - 2 - i;
    test_check(ordered, "nearest touching lights only");
    mat4_t world = mat_mul(mat_translate(vec_make(5, 0, 0)), mat_scale(vec_make(1, 1, -2)));
    lights[0] = (light_t){.position = {2, 0, 0}, .range_m = 1};
    lights[1] = (light_t){.position = {8, 0, 0}, .range_m = 1};
    lights[2] = (light_t){.position = {8.001f, 0, 0}, .range_m = 1};
    list.count = 3;
    n = light_select(out, list, world, 1);
    test_check(n == 2 && out[0] == 0 && out[1] == 1, "scaled tangency and stable ties");
    test_check(light_select(out, (light_list_t){0}, world, 1) == 0, "empty list");
    test_check(light_select(NULL, list, world, 1) == 0, "missing output array");
}

static void test_light_bounds(void)
{
    size_t out[LIGHTS_PER_DRAW] = {0};
    light_t lights[LIGHTS_PER_DRAW + 1];
    for (size_t i = 0; i < LIGHTS_PER_DRAW; i++)
        lights[i] = (light_t){.position = {4.25f, 0, 0}, .range_m = 0.1f};
    lights[LIGHTS_PER_DRAW] = (light_t){.position = {5, 0, 0}, .range_m = 2};
    /* Rotating the local unit sphere before applying the parent's scale cannot
     * increase its maximum world radius beyond four. */
    mat4_t parent = mat_scale(vec_make(4, 1, 1));
    mat4_t child = mat_rotate_z(0.4f);
    mat4_t world = mat_mul(parent, child);
    light_list_t list = {.lights = lights, .count = LIGHTS_PER_DRAW + 1};
    size_t n = light_select(out, list, world, 1);
    test_check(n == 1 && out[0] == LIGHTS_PER_DRAW, "rotated child keeps reaching light");

    list.count = 1;
    /* This basis has stretch sqrt(2). The emitter reaches the sphere by less than
     * one float spacing at that radius. */
    world = mat_identity();
    world.m[1] = 1;
    world.m[MAT_ORDER] = -1;
    lights[0] = (light_t){.position = {1.5f, 0, 0}, .range_m = 0.08578645f};
    test_check(light_select(out, list, world, 1) == 1, "near tangent at irrational stretch");

    lights[0] = (light_t){.position = {2, 0, 0}, .range_m = 0.5f};
    world = mat_scale(vec_make(1e20f, 1, 1));
    test_check(light_select(out, list, world, 1e-20f) == 0, "large finite scale");
    lights[0].position.x = 1;
    world = mat_scale(vec_make(1e-24f, 1e-24f, 1e-24f));
    test_check(light_select(out, list, world, 1e24f) == 1, "small finite scale");
}

static void test_light_ties(void)
{
    size_t out[LIGHTS_PER_DRAW] = {0};
    light_t lights[LIGHTS_PER_DRAW + 1];
    for (size_t i = 0; i <= LIGHTS_PER_DRAW; i++) {
        lights[i] = (light_t){
            .type = i % 2 ? LIGHT_POINT : LIGHT_SPOT,
            .position = {4, 0, 0}, .direction = {-1, 0, 0}, .outer_rad = 1, .range_m = 4
        };
    }
    light_list_t list = {.lights = lights, .count = LIGHTS_PER_DRAW + 1};
    for (size_t step = 0; step < 3; step++) {
        bool closer = step == 1;
        lights[LIGHTS_PER_DRAW].position.x = closer ? nextafterf(4, 0) : 4;
        size_t n = light_select(out, list, mat_identity(), 0);
        bool ordered = n == LIGHTS_PER_DRAW;
        for (size_t i = 0; i < n; i++) {
            size_t expected = i;
            if (closer)
                expected = i ? i - 1 : LIGHTS_PER_DRAW;
            ordered = ordered && out[i] == expected;
        }
        test_check(ordered, "nearest mixed lights, stable ties at capacity");
    }
}
