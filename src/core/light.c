/* light.c: punctual light attenuation and per-mesh selection. */

#include <math.h>
#include <stdint.h>

#include "nn3d/light.h"

static const float LIGHT_HALF_PI = 1.570796327f;
static const float LIGHT_MIN_DISTANCE_M = 0.01f;
static const float LIGHT_SMOOTH_SCALE = 3.0f;
static const float LIGHT_SMOOTH_SLOPE = 2.0f;

/* True when all three components are finite. */
static bool light_finite(vec3_t v);

/* Bounds the model's largest stretch, including shear from scaled parent nodes. */
static float light_stretch(mat4_t world);

bool light_valid(const light_t *light)
{
    if (light == NULL || !light_finite(light->position) || !light_finite(light->color))
        return false;
    vec3_t c = light->color;
    if (c.x < 0 || c.y < 0 || c.z < 0 || !isfinite(light->intensity) ||
        light->intensity < 0 || !light_finite(vec_scale(c, light->intensity)) ||
        !(light->range_m > 0) || !isfinite(light->range_m))
        return false;
    if (light->type == LIGHT_POINT)
        return true;
    if (light->type != LIGHT_SPOT || !light_finite(light->direction))
        return false;
    vec3_t axis = vec_normalize(light->direction);
    return vec_dot(axis, axis) > 0 && light->inner_rad >= 0 &&
           light->outer_rad <= LIGHT_HALF_PI && light->inner_rad < light->outer_rad &&
           cosf(light->inner_rad) > cosf(light->outer_rad);
}

float light_attenuation(float distance_m, float range_m)
{
    if (!(distance_m >= 0) || !(distance_m < range_m) || !isfinite(range_m))
        return 0;
    float ratio = distance_m / range_m;
    float square = ratio * ratio;
    float window = 1.0f - square * square;
    float distance = fmaxf(distance_m, LIGHT_MIN_DISTANCE_M);
    return window * window / (distance * distance);
}

float light_cone(const light_t *light, float cosine)
{
    if (light == NULL || !isfinite(cosine))
        return 0;
    if (light->type == LIGHT_POINT)
        return 1;
    float end = cosf(light->outer_rad);
    float t = vec_clampf((cosine - end) / (cosf(light->inner_rad) - end), 0, 1);
    return t * t * (LIGHT_SMOOTH_SCALE - LIGHT_SMOOTH_SLOPE * t);
}

size_t light_select(size_t *out_indices, const light_t *lights, size_t count,
                    mat4_t world, float radius_m)
{
    if (out_indices == NULL || lights == NULL || count == 0 ||
        count > SIZE_MAX / sizeof(*lights) || radius_m < 0 || !isfinite(radius_m))
        return 0;
    vec3_t center = mat_translation(world);
    double radius = (double)radius_m * light_stretch(world);
    double nearest[LIGHTS_PER_DRAW];
    size_t used = 0;
    for (size_t i = 0; i < count; i++) {
        vec3_t p = lights[i].position;
        double x = (double)p.x - center.x;
        double y = (double)p.y - center.y;
        double z = (double)p.z - center.z;
        double distance = x * x + y * y + z * z;
        double reach = radius + lights[i].range_m;
        if (distance > reach * reach)
            continue;
        size_t slot = used;
        while (slot > 0 && distance < nearest[slot - 1]) {
            if (slot < LIGHTS_PER_DRAW) {
                nearest[slot] = nearest[slot - 1];
                out_indices[slot] = out_indices[slot - 1];
            }
            slot--;
        }
        if (slot == LIGHTS_PER_DRAW)
            continue;
        nearest[slot] = distance;
        out_indices[slot] = i;
        if (used < LIGHTS_PER_DRAW)
            used++;
    }
    return used;
}

static bool light_finite(vec3_t v)
{
    return isfinite(v.x) && isfinite(v.y) && isfinite(v.z);
}

static float light_stretch(mat4_t world)
{
    /* The largest absolute row sum of M^T M bounds its largest eigenvalue.
     * With orthogonal axes this is just the square of the largest scale. */
    vec3_t x = mat_mul_dir(world, vec_make(1, 0, 0));
    vec3_t y = mat_mul_dir(world, vec_up());
    vec3_t z = mat_mul_dir(world, vec_make(0, 0, 1));
    float xy = fabsf(vec_dot(x, y));
    float xz = fabsf(vec_dot(x, z));
    float yz = fabsf(vec_dot(y, z));
    float a = vec_dot(x, x) + xy + xz;
    float b = vec_dot(y, y) + xy + yz;
    float c = vec_dot(z, z) + xz + yz;
    return sqrtf(fmaxf(a, fmaxf(b, c)));
}
