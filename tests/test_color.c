/* Check reference values independently of the round trip. */
#include <math.h>

#include "nn3d/color.h"
#include "test.h"

void test_color_run(void)
{
    test_check(color_srgb_to_linear(0) == 0 && color_linear_to_srgb(0) == 0,
               "sRGB black is exact");
    test_check(color_srgb_to_linear(1) == 1 && color_linear_to_srgb(1) == 1,
               "sRGB white is exact");
    vec3_t decoded = color_linear_rgb(vec_make(0.04045f, 128.0f / 255, 0.5f));
    test_check(vec_near(decoded, vec_make(0.0031308f, 0.2158605f, 0.2140411f), 0.000001f),
               "sRGB knee and midtones");
    for (unsigned i = 0; i <= 255; i++) {
        float encoded = (float)i / 255;
        float result = color_linear_to_srgb(color_srgb_to_linear(encoded));
        test_check(fabsf(result - encoded) <= 1.0f / 255, "sRGB round trip");
    }
}
