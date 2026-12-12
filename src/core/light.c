/* light.c: punctual light attenuation and per-mesh selection. */

#include <assert.h>
#include <float.h>
#include <math.h>
#include <stdint.h>

#include "nn3d/light.h"

static const float LIGHT_HALF_PI = 1.570796327f;
static const float LIGHT_SMOOTH_SCALE = 3.0f;
static const float LIGHT_SMOOTH_SLOPE = 2.0f;

/* Stable partial sort. The caller owns the output array throughout selection. */
typedef struct {
    size_t *indices;
    double squared[LIGHTS_PER_DRAW];
    size_t used;
} light_selection_t;

/* True when all three components are finite. */
static bool light_is_finite(vec3_t v);

/* True for a strictly positive finite reach. */
static bool light_is_range_valid(float range_m);

/* A borrowed spotlight requires a nonzero axis and distinct cone cosines. */
static bool light_is_spot_valid(const light_t *light);

/* Check the borrowed array bounds without walking the entries again per mesh. */
static bool light_has_storage(light_list_t list);

/* Bounds the model's largest stretch, including shear from scaled parent nodes. */
static double light_stretch(mat4_t world);

/* Absolute row-sum bound on the Gram matrix of three basis vectors. */
static double light_gram_bound(vec3_t x, vec3_t y, vec3_t z);

/* Accumulate squared scales without overflowing or underflowing float products. */
static double light_dot(vec3_t a, vec3_t b);

/* Insert one touching emitter if it improves the nearest list. Preserve equal-distance ties. */
static void light_insert(light_selection_t *selection, size_t index, double squared);

bool light_is_valid(const light_t *light)
{
    if (light == NULL || !light_is_finite(light->position) || !light_is_finite(light->color))
        return false;
    vec3_t c = light->color;
    if (c.x < 0 || c.y < 0 || c.z < 0 || !isfinite(light->intensity) ||
        light->intensity < 0 || !light_is_range_valid(light->range_m))
        return false;
    /* The product is uploaded as floats. Validate before multiplying at that precision. */
    double scale = light->intensity;
    if (scale * c.x > FLT_MAX || scale * c.y > FLT_MAX || scale * c.z > FLT_MAX)
        return false;
    return light->type == LIGHT_POINT || (light->type == LIGHT_SPOT && light_is_spot_valid(light));
}

bool light_list_is_valid(light_list_t list)
{
    if (!light_has_storage(list))
        return false;
    for (size_t i = 0; i < list.count; i++) {
        if (!light_is_valid(&list.lights[i]))
            return false;
    }
    return true;
}

float light_attenuation(float distance_m, float range_m)
{
    if (!(distance_m >= 0) || !light_is_range_valid(range_m) || distance_m >= range_m)
        return 0;
    float ratio = distance_m / range_m;
    float square = ratio * ratio;
    float window = 1.0f - square * square;
    float distance = fmaxf(distance_m, (float)LIGHT_MIN_DISTANCE_M);
    /* Divide first to match the shader and avoid overflowing a finite squared distance. */
    float falloff = window / distance;
    return falloff * falloff;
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

size_t light_select(size_t *out_indices, light_list_t list, mat4_t world, float radius_m)
{
    if (out_indices == NULL || list.count == 0 || !light_has_storage(list) ||
        radius_m < 0 || !isfinite(radius_m))
        return 0;
    vec3_t center = mat_translation(world);
    double radius = (double)radius_m * light_stretch(world);
    light_selection_t selection = {.indices = out_indices};
    for (size_t i = 0; i < list.count; i++) {
        vec3_t p = list.lights[i].position;
        double x = (double)p.x - center.x;
        double y = (double)p.y - center.y;
        double z = (double)p.z - center.z;
        double squared = x * x + y * y + z * z;
        float range_m = list.lights[i].range_m;
        double reach = radius + range_m;
        if (squared <= reach * reach && light_is_range_valid(range_m))
            light_insert(&selection, i, squared);
    }
    return selection.used;
}

static bool light_is_finite(vec3_t v)
{
    return isfinite(v.x) && isfinite(v.y) && isfinite(v.z);
}

static bool light_is_range_valid(float range_m)
{
    return range_m > 0 && isfinite(range_m);
}

static bool light_is_spot_valid(const light_t *light)
{
    assert(light && light->type == LIGHT_SPOT);
    vec3_t axis = light->direction;
    if (!light_is_finite(axis) || (axis.x == 0 && axis.y == 0 && axis.z == 0))
        return false;
    return light->inner_rad >= 0 && light->outer_rad <= LIGHT_HALF_PI &&
           light->inner_rad < light->outer_rad &&
           cosf(light->inner_rad) > cosf(light->outer_rad);
}

static bool light_has_storage(light_list_t list)
{
    return list.count == 0 || (list.lights != NULL && list.count <= SIZE_MAX / sizeof(light_t));
}

static double light_stretch(mat4_t world)
{
    /* M^T M and M M^T have the same largest eigenvalue. The column bound is tight
     * for rotation after scale, the row bound for a rotated child of a scaled parent.
     * Taking the smaller bound stays conservative for general shear. */
    vec3_t x = mat_right(world);
    vec3_t y = mat_up_axis(world);
    vec3_t z = mat_mul_dir(world, vec_make(0, 0, 1));
    double columns = light_gram_bound(x, y, z);
    double rows = light_gram_bound(vec_make(x.x, y.x, z.x), vec_make(x.y, y.y, z.y),
                                   vec_make(x.z, y.z, z.z));
    return sqrt(fmin(columns, rows));
}

static double light_gram_bound(vec3_t x, vec3_t y, vec3_t z)
{
    double xy = fabs(light_dot(x, y));
    double xz = fabs(light_dot(x, z));
    double yz = fabs(light_dot(y, z));
    double a = light_dot(x, x) + xy + xz;
    double b = light_dot(y, y) + xy + yz;
    double c = light_dot(z, z) + xz + yz;
    return fmax(a, fmax(b, c));
}

static double light_dot(vec3_t a, vec3_t b)
{
    return (double)a.x * b.x + (double)a.y * b.y + (double)a.z * b.z;
}

static void light_insert(light_selection_t *selection, size_t index, double squared)
{
    assert(selection != NULL && selection->indices != NULL);
    assert(selection->used <= LIGHTS_PER_DRAW);
    size_t slot = selection->used;
    while (slot > 0 && squared < selection->squared[slot - 1]) {
        if (slot < LIGHTS_PER_DRAW) {
            selection->squared[slot] = selection->squared[slot - 1];
            selection->indices[slot] = selection->indices[slot - 1];
        }
        slot--;
    }
    if (slot == LIGHTS_PER_DRAW)
        return;
    selection->squared[slot] = squared;
    selection->indices[slot] = index;
    if (selection->used < LIGHTS_PER_DRAW)
        selection->used++;
}
