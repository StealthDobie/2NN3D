/* IEC 61966-2-1 piecewise transfer functions for display-referred inputs. */
#include <math.h>

#include "nn3d/color.h"

static const float COLOR_ENCODED_KNEE = 0.04045f;
static const float COLOR_LINEAR_KNEE = 0.0031308f;
static const float COLOR_GAIN = 12.92f;
static const float COLOR_OFFSET = 0.055f;
static const float COLOR_SCALE = 1.055f;
static const float COLOR_POWER = 2.4f;

float color_srgb_to_linear(float encoded)
{
    if (encoded >= 1)
        return 1;
    if (encoded <= COLOR_ENCODED_KNEE)
        return fmaxf(0, encoded) / COLOR_GAIN;
    return powf((encoded + COLOR_OFFSET) / COLOR_SCALE, COLOR_POWER);
}

float color_linear_to_srgb(float linear)
{
    if (linear >= 1)
        return 1;
    if (linear <= COLOR_LINEAR_KNEE)
        return fmaxf(0, linear) * COLOR_GAIN;
    return COLOR_SCALE * powf(linear, 1 / COLOR_POWER) - COLOR_OFFSET;
}

vec3_t color_linear_rgb(vec3_t encoded)
{
    return vec_make(color_srgb_to_linear(encoded.x), color_srgb_to_linear(encoded.y),
                    color_srgb_to_linear(encoded.z));
}
