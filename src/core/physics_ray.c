/* physics_ray.c: intersects a finite segment with the occupied bodies in a world. */

#include <assert.h>
#include <math.h>

#include "physics_ray.h"

enum { PHYSICS_INTERVAL_SIZE = 2 };

/* Clips the in-out entry/exit interval to one slab. Parallel rays avoid division. */
static bool physics_is_slab_hit(float interval[PHYSICS_INTERVAL_SIZE], float start,
                                float delta, float half);

/* Finds the first fraction touching the inflated body, or one when it is clear. */
static float physics_find_hit(physics_ray_t ray, const physics_body_t *body, vec3_t center);

physics_status_t physics_cast_segment(float *out_fraction, const physics_world_t *world,
                                      physics_ray_t ray)
{
    if (world == NULL)
        return PHYSICS_ERR_ARG;
    return physics_cast_segment_at(out_fraction, world, world->scene, ray);
}

physics_status_t physics_cast_segment_at(float *out_fraction, const physics_world_t *world,
                                         const scene_t *poses, physics_ray_t ray)
{
    if (out_fraction == NULL || world == NULL || poses == NULL ||
        !isfinite(ray.clearance_m) || ray.clearance_m < 0)
        return PHYSICS_ERR_ARG;
    float fraction = 1;
    for (size_t idx = 0; idx < world->count; idx++) {
        const physics_body_t *body = &world->bodies[idx];
        if (!body->occupied)
            continue;
        size_t node = NN_NONE;
        if (scene_resolve_ref(poses, &node, body->node) != SCENE_OK)
            return PHYSICS_ERR_SCENE;
        if (node == ray.ignore_node)
            continue;
        vec3_t center = vec_zero();
        scene_status_t status = scene_world_position(poses, &center, node);
        if (status != SCENE_OK)
            return PHYSICS_ERR_SCENE;
        fraction = fminf(fraction, physics_find_hit(ray, body, center));
    }
    *out_fraction = fraction;
    return PHYSICS_OK;
}

static bool physics_is_slab_hit(float interval[PHYSICS_INTERVAL_SIZE], float start,
                                float delta, float half)
{
    assert(interval != NULL);
    if (delta == 0)
        return fabsf(start) <= half;
    float a = (-half - start) / delta;
    float b = (half - start) / delta;
    interval[0] = fmaxf(interval[0], fminf(a, b));
    interval[1] = fminf(interval[1], fmaxf(a, b));
    return interval[0] <= interval[1];
}

static float physics_find_hit(physics_ray_t ray, const physics_body_t *body, vec3_t center)
{
    vec3_t local = vec_sub(ray.start, center);
    if (body->shape == PHYSICS_SHAPE_AABB) {
        float interval[PHYSICS_INTERVAL_SIZE] = {0, 1};
        vec3_t padding = vec_make(ray.clearance_m, ray.clearance_m, ray.clearance_m);
        vec3_t half = vec_add(body->half_m, padding);
        bool hit_x = physics_is_slab_hit(interval, local.x, ray.delta.x, half.x);
        bool hit_y = physics_is_slab_hit(interval, local.y, ray.delta.y, half.y);
        bool hit_z = physics_is_slab_hit(interval, local.z, ray.delta.z, half.z);
        if (!hit_x || !hit_y || !hit_z)
            return 1;
        return interval[0];
    }
    float radius = body->radius_m + ray.clearance_m;
    float c = vec_dot(local, local) - radius * radius;
    if (c <= 0)
        return 0;
    float a = vec_dot(ray.delta, ray.delta);
    float b = vec_dot(local, ray.delta);
    float discriminant = b * b - a * c;
    if (a == 0 || b >= 0 || discriminant < 0)
        return 1;
    return fminf(1, (-b - sqrtf(discriminant)) / a);
}
