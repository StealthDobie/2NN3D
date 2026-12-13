#ifndef NN_COLOR_H
#define NN_COLOR_H

#include "nn3d/vec.h"

/* Decode one normalized sRGB channel, clamping values outside the unit interval. */
float color_srgb_to_linear(float encoded);

/* Encode one linear channel for display, clamping values outside the unit interval. */
float color_linear_to_srgb(float linear);

/* Decode an RGB constant authored in display space. */
vec3_t color_linear_rgb(vec3_t encoded);

#endif /* NN_COLOR_H */
