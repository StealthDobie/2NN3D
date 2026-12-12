/* test_color.c: check reference values independently of the round trip. */

#include <math.h>
#include <stdint.h>

#include "nn3d/color.h"
#include "test.h"

static const vec3_t TEST_COLOR_CODES = {.x = 0.04045f, .y = 128.0f / UINT8_MAX, .z = 0.5f};
static const vec3_t TEST_COLOR_LINEAR = {.x = 0.0031308f, .y = 0.2158605f, .z = 0.2140411f};
static const float TEST_COLOR_EPS = 0.000001f;

void test_color_run(void)
{
    test_check(color_srgb_to_linear(0) == 0 && color_linear_to_srgb(0) == 0,
               "sRGB black is exact");
    test_check(color_srgb_to_linear(1) == 1 && color_linear_to_srgb(1) == 1,
               "sRGB white is exact");
    vec3_t decoded = color_linear_rgb(TEST_COLOR_CODES);
    test_check(vec_near(decoded, TEST_COLOR_LINEAR, TEST_COLOR_EPS),
               "sRGB knee and midtones");
    for (uint32_t i = 0; i <= UINT8_MAX; i++) {
        float encoded = (float)i / UINT8_MAX;
        float result = color_linear_to_srgb(color_srgb_to_linear(encoded));
        test_check(fabsf(result - encoded) <= 1.0f / UINT8_MAX, "sRGB round trip");
    }
}
