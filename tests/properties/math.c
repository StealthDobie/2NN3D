/* Checks unit-quaternion normalization and length-preserving rotations over seeded samples. */

#include <float.h>
#include <math.h>
#include <stdio.h>

#include "nn3d/quat.h"
#include "property.h"

enum { PROPERTY_ROTATIONS = 512 };
static const float PROPERTY_QUAT_EPS = 8.0f * FLT_EPSILON;

/* Draws vector components in a specified order so native and web generators agree. */
static vec3_t property_vector(property_rng_t *rng);

bool property_math(uint32_t seed)
{
    property_rng_t rng = { .state = seed };
    size_t nonunit = 0;
    size_t moved = 0;
    for (size_t i = 0; i < PROPERTY_ROTATIONS; i++) {
        vec3_t axis = property_vector(&rng);
        quat_t raw = { .imaginary = axis, .w = property_float(&rng, -4, 4) };
        quat_t unit = {0};
        quat_t again = {0};
        if (quat_normalize(&unit, raw) != QUAT_OK || quat_normalize(&again, unit) != QUAT_OK)
            return false;
        vec3_t v = property_vector(&rng);
        vec3_t rotated = mat_mul_dir(quat_matrix(unit), v);
        float squared = vec_dot(unit.imaginary, unit.imaginary) + unit.w * unit.w;
        float length = vec_length(v);
        float error = fabsf(length - vec_length(rotated));
        if (!(fabsf(squared - 1) <= PROPERTY_QUAT_EPS && error <= PROPERTY_QUAT_EPS * length &&
              vec_length(vec_sub(unit.imaginary, again.imaginary)) <= PROPERTY_QUAT_EPS &&
              fabsf(unit.w - again.w) <= PROPERTY_QUAT_EPS)) {
            fprintf(stderr, "Quaternion or rotation property failed at sample %zu\n", i);
            return false;
        }
        nonunit += fabsf(vec_dot(axis, axis) + raw.w * raw.w - 1) > PROPERTY_QUAT_EPS;
        moved += vec_length(vec_sub(v, rotated)) > PROPERTY_QUAT_EPS;
    }
    printf("Math non-unit inputs %zu, vectors changed by rotation %zu\n", nonunit, moved);
    return nonunit && moved;
}

static vec3_t property_vector(property_rng_t *rng)
{
    float x = property_float(rng, -4, 4);
    float y = property_float(rng, -4, 4);
    float z = property_float(rng, -4, 4);
    return vec_make(x, y, z);
}
