/* test_light.c: photometry, cone limits and stable per-mesh selection. */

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

void test_light_run(void)
{
    test_light_window();
    test_light_spot();
    test_light_selection();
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
    test_check(light_valid(&light) && light_cone(&light, -1) == 1, "omnidirectional");
    light.type = LIGHT_SPOT;
    light.inner_rad = 0.2f;
    light.outer_rad = 0.6f;
    test_check(!light_valid(&light), "spot requires direction");
    light.direction = vec_up();
    float inner = cosf(light.inner_rad);
    float outer = cosf(light.outer_rad);
    test_check(light_valid(&light) && light_cone(&light, inner) == 1 &&
               light_cone(&light, 1) == 1, "spot core");
    test_check(light_cone(&light, outer) == 0 && light_cone(&light, -1) == 0,
               "outside spot");
    test_check(test_near(light_cone(&light, (inner + outer) * 0.5f), 0.5f), "fade midpoint");
    light.outer_rad = light.inner_rad;
    test_check(!light_valid(&light), "zero cone width");
    light.type = LIGHT_POINT;
    light.color.y = -1;
    test_check(!light_valid(&light), "negative light colour");
    light.color.y = 1;
    light.position.x = NAN;
    test_check(!light_valid(&light), "nonfinite light");
}

static void test_light_selection(void)
{
    size_t out[LIGHTS_PER_DRAW];
    light_t lights[LIGHT_TEST_COUNT];
    for (size_t i = 0; i < LIGHT_TEST_COUNT; i++) {
        lights[i] = (light_t){.range_m = LIGHT_TEST_COUNT};
        lights[i].position.x = (float)(LIGHT_TEST_COUNT - i);
    }
    lights[LIGHT_TEST_COUNT - 1].range_m = 0.5f;
    size_t n = light_select(out, lights, LIGHT_TEST_COUNT, mat_identity(), 0);
    bool ordered = n == LIGHTS_PER_DRAW;
    for (size_t i = 0; i < n; i++)
        ordered = ordered && out[i] == LIGHT_TEST_COUNT - 2 - i;
    test_check(ordered, "nearest touching lights only");
    mat4_t world = mat_mul(mat_translate(vec_make(5, 0, 0)), mat_scale(vec_make(1, 1, -2)));
    lights[0] = (light_t){.position = {2, 0, 0}, .range_m = 1};
    lights[1] = (light_t){.position = {8, 0, 0}, .range_m = 1};
    lights[2] = (light_t){.position = {8.001f, 0, 0}, .range_m = 1};
    n = light_select(out, lights, 3, world, 1);
    test_check(n == 2 && out[0] == 0 && out[1] == 1, "scaled tangency and stable ties");
    test_check(light_select(out, NULL, 0, world, 1) == 0, "empty list");
    test_check(light_select(NULL, lights, 1, world, 1) == 0, "missing output array");
}
