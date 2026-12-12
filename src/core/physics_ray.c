/* physics_ray.c: segment and sphere queries against live or recorded colliders. */

#include <assert.h>
#include <float.h>
#include <math.h>

#include "physics_ray.h"

static const double PHYSICS_SPHERE_MISS = -1;
static const double PHYSICS_TRAVEL_GUARD = 1 + 4 * DBL_EPSILON;
static const double PHYSICS_DISCRIMINANT_ERROR = 8 * DBL_EPSILON;

typedef struct {
    double enter;
    double leave;
    vec3_t normal;
} physics_interval_t;

/* Retain double precision when subtracting a translated centre from the ray start. */
typedef struct {
    double x;
    double y;
    double z;
} physics_offset_t;

typedef struct {
    double start;
    double delta;
    double half;
} physics_slab_t;

/* Compare candidates without rounding their entry fractions to float. */
typedef struct {
    physics_ray_t ray;
    physics_segment_hit_t hit;
    double closest;
} physics_cast_t;

/* Keep the caller's overlap buffer intact until all live node references resolve. */
typedef struct {
    size_t slots[PHYSICS_MAX_BODIES];
    size_t count;
} physics_matches_t;

/* Build an occupied geometry view for the common kernel. The historical
 * reference belongs to the record, never to a live world slot. */
static physics_body_t physics_restore_shape(const physics_collider_t *collider);

/* Update the closest hit without changing the order of equal-distance hits. */
static void physics_test_shape(physics_cast_t *cast, const physics_body_t *body,
                               vec3_t center, nn_ref_t ref);

/* Resolve all live positions before evicting a retained tick. */
static physics_status_t physics_capture_centers(const physics_world_t *world, vec3_t *centers);

/* Store the resolved shapes in ascending slot order. */
static void physics_store_frame(physics_frame_t *frame, const physics_world_t *world,
                                const vec3_t *centers);

/* Both time domains start with a miss, including at the endpoint. */
static physics_cast_t physics_start_cast(physics_ray_t ray);

/* Validate caller-owned storage before doing any address arithmetic. */
static bool physics_is_valid_history(const physics_history_t *history);

/* Select a retained tick or return NULL for future, empty or invalid history. */
static const physics_frame_t *physics_select_frame(const physics_history_t *history,
                                                   uint64_t *selected, uint64_t tick);

/* True when the exact lifetime was excluded, including a slot later reused. */
static bool physics_is_ignored(nn_ref_t ref, nn_ref_t ignore);

/* Require a finite ray start, delta and nonnegative clearance. */
static bool physics_is_valid_ray(physics_ray_t ray);

/* Check buffer storage and the closed sphere common to both query paths. */
static bool physics_is_valid_sphere(const physics_overlaps_t *out, physics_sphere_t sphere);

/* The caller may probe the total with a null, zero-capacity output buffer. */
static bool physics_is_valid_overlap(const physics_overlaps_t *out,
                                      const physics_world_t *world, physics_sphere_t sphere);

/* Gather intersecting slots in world order before publishing any references. */
static physics_status_t physics_collect_matches(physics_matches_t *matches,
                                                const physics_world_t *world,
                                                physics_sphere_t sphere);

/* Store only the prefix that fits. Count every match, including a size-only probe. */
static void physics_append_match(physics_overlaps_t *out, nn_ref_t ref);

/* Report truncation after the entire live or recorded set has been visited. */
static physics_status_t physics_overlap_status(const physics_overlaps_t *out);

/* Share hit selection between simulation and presentation poses. */
static physics_status_t physics_hit_at(physics_segment_hit_t *out, const physics_world_t *world,
                                       const scene_t *poses, physics_ray_t ray);

/* Validate the output, pose source and finite geometry before traversing slots. */
static bool physics_is_valid_cast(const physics_segment_hit_t *out, const physics_world_t *world,
                                  const scene_t *poses, physics_ray_t ray);

/* Visit the eligible bodies, retaining a single closest hit. */
static physics_status_t physics_find_closest(physics_cast_t *cast,
                                             const physics_world_t *world, const scene_t *poses);

/* Publish the selected hit or the endpoint fraction and an empty reference. */
static void physics_publish_hit(physics_segment_hit_t *out, const physics_cast_t *cast);

/* Reject nonfinite query positions and directions. */
static bool physics_is_finite(vec3_t v);

/* Resolve a live root before testing its position, even if an earlier body already hit. */
static physics_status_t physics_consider(physics_cast_t *cast, const scene_t *poses,
                                         const physics_body_t *body, size_t slot);

/* Normalize even a short direction or return up when there is no direction. */
static vec3_t physics_unit(double x, double y, double z);

/* Clip an entry/exit interval to one box slab and record the latest entry face. */
static bool physics_clip(physics_interval_t *interval, physics_slab_t slab, vec3_t axis);

/* Find the first intersection in [0,1]. The caller initializes the interval. */
static bool physics_find_hit(physics_interval_t *interval, physics_ray_t ray,
                             const physics_body_t *body, vec3_t center);

/* Sphere entry from a relative start. A negative fraction or one past the end is a miss. */
static double physics_sphere_entry(physics_offset_t start, vec3_t delta, double radius);

/* Re-evaluate a grazing or endpoint intersection with the nearest point on the segment. */
static double physics_nearest_gap(physics_offset_t start, vec3_t delta, double t, double squared);

/* Include tangencies to a sphere or a box, including its edges and corners. */
static bool physics_touches(physics_sphere_t sphere, const physics_body_t *body, vec3_t center);

physics_status_t physics_cast_segment(float *out_fraction, const physics_world_t *world,
                                      physics_ray_t ray)
{
    if (world == NULL)
        return PHYSICS_ERR_ARG;
    return physics_cast_segment_at(out_fraction, world, world->scene, ray);
}

physics_status_t physics_cast_segment_hit(physics_segment_hit_t *out, const physics_world_t *world,
                                          physics_ray_t ray)
{
    if (world == NULL)
        return PHYSICS_ERR_ARG;
    return physics_hit_at(out, world, world->scene, ray);
}

physics_status_t physics_overlap_sphere(physics_overlaps_t *out, const physics_world_t *world,
                                        physics_sphere_t sphere)
{
    if (!physics_is_valid_overlap(out, world, sphere))
        return PHYSICS_ERR_ARG;
    physics_matches_t matches = {0};
    physics_status_t status = physics_collect_matches(&matches, world, sphere);
    if (status != PHYSICS_OK)
        return status;
    /* A size query need not fetch any live generations. */
    out->count = 0;
    for (size_t i = 0; i < matches.count; ++i) {
        if (out->count == out->capacity) {
            out->count = matches.count;
            break;
        }
        size_t slot = matches.slots[i];
        nn_ref_t ref = { .slot = slot, .generation = world->bodies[slot].generation };
        physics_append_match(out, ref);
    }
    return physics_overlap_status(out);
}

physics_status_t physics_cast_segment_at(float *out_fraction, const physics_world_t *world,
                                         const scene_t *poses, physics_ray_t ray)
{
    if (out_fraction == NULL)
        return PHYSICS_ERR_ARG;
    physics_segment_hit_t hit = {0};
    physics_status_t status = physics_hit_at(&hit, world, poses, ray);
    if (status == PHYSICS_OK)
        *out_fraction = hit.fraction;
    return status;
}

physics_status_t physics_history_init(physics_history_t *history, physics_frame_t *frames,
                                      size_t capacity)
{
    if (!history || !frames || !capacity || capacity > SIZE_MAX / sizeof(*frames))
        return PHYSICS_ERR_ARG;
    *history = (physics_history_t){.frames = frames, .capacity = capacity};
    return PHYSICS_OK;
}

physics_status_t physics_history_record(physics_history_t *history, const physics_world_t *world,
                                        uint64_t tick)
{
    if (!physics_is_valid_history(history) || !world || !world->scene ||
        world->count > PHYSICS_MAX_BODIES ||
        (history->count && (history->tick == UINT64_MAX || tick != history->tick + 1)))
        return PHYSICS_ERR_ARG;
    vec3_t centers[PHYSICS_MAX_BODIES] = {0};
    physics_status_t status = physics_capture_centers(world, centers);
    if (status != PHYSICS_OK)
        return status;
    size_t next = history->count ? (history->latest + 1) % history->capacity : 0;
    physics_store_frame(&history->frames[next], world, centers);
    history->latest = next;
    history->tick = tick;
    if (history->count < history->capacity)
        ++history->count;
    return PHYSICS_OK;
}

physics_status_t physics_history_cast(const physics_history_t *history, physics_segment_hit_t *out,
                                      physics_rewind_t *rewind, physics_ray_t ray)
{
    if (!out || !rewind || ray.ignore_node != NN_NONE || !physics_is_valid_ray(ray))
        return PHYSICS_ERR_ARG;
    uint64_t selected = 0;
    const physics_frame_t *frame = physics_select_frame(history, &selected, rewind->tick);
    if (frame == NULL)
        return PHYSICS_ERR_ARG;
    physics_cast_t cast = physics_start_cast(ray);
    for (size_t i = 0; i < frame->count; ++i) {
        const physics_collider_t *item = &frame->colliders[i];
        if (physics_is_ignored(item->ref, rewind->ignore) || (ray.ignore_triggers && item->trigger))
            continue;
        physics_body_t body = physics_restore_shape(item);
        physics_test_shape(&cast, &body, item->center, item->ref);
    }
    physics_publish_hit(out, &cast);
    rewind->sampled = selected;
    return PHYSICS_OK;
}

physics_status_t physics_history_overlap_sphere(const physics_history_t *history,
                                                physics_overlaps_t *out,
                                                physics_rewind_t *rewind, physics_sphere_t sphere)
{
    if (!rewind || sphere.ignore_node != NN_NONE || !physics_is_valid_sphere(out, sphere))
        return PHYSICS_ERR_ARG;
    uint64_t selected = 0;
    const physics_frame_t *frame = physics_select_frame(history, &selected, rewind->tick);
    if (frame == NULL)
        return PHYSICS_ERR_ARG;
    out->count = 0;
    for (size_t i = 0; i < frame->count; ++i) {
        const physics_collider_t *item = &frame->colliders[i];
        physics_body_t body = physics_restore_shape(item);
        if (physics_is_ignored(item->ref, rewind->ignore) ||
            !physics_touches(sphere, &body, item->center))
            continue;
        physics_append_match(out, item->ref);
    }
    rewind->sampled = selected;
    return physics_overlap_status(out);
}

static physics_status_t physics_capture_centers(const physics_world_t *world, vec3_t *centers)
{
    assert(world && world->scene && centers && world->count <= PHYSICS_MAX_BODIES);
    for (size_t i = 0; i < world->count; ++i) {
        const physics_body_t *body = &world->bodies[i];
        if (!body->occupied)
            continue;
        size_t node = NN_NONE;
        if (scene_resolve_ref(world->scene, &node, body->node) != SCENE_OK ||
            scene_world_position(world->scene, &centers[i], node) != SCENE_OK ||
            !physics_is_finite(centers[i]))
            return PHYSICS_ERR_SCENE;
    }
    return PHYSICS_OK;
}

static void physics_store_frame(physics_frame_t *frame, const physics_world_t *world,
                                const vec3_t *centers)
{
    assert(frame && world && centers && world->count <= PHYSICS_MAX_BODIES);
    frame->count = 0;
    for (size_t i = 0; i < world->count; ++i) {
        const physics_body_t *body = &world->bodies[i];
        if (!body->occupied)
            continue;
        frame->colliders[frame->count++] = (physics_collider_t){
            .ref = { .slot = i, .generation = body->generation },
            .center = centers[i], .half_m = body->half_m, .radius_m = body->radius_m,
            .shape = body->shape, .trigger = body->trigger
        };
    }
}

static physics_cast_t physics_start_cast(physics_ray_t ray)
{
    return (physics_cast_t){
        .ray = ray, .hit = {.body = NN_REF_NONE, .fraction = 1}, .closest = 1
    };
}

static bool physics_is_valid_ray(physics_ray_t ray)
{
    return physics_is_finite(ray.start) && physics_is_finite(ray.delta) &&
           isfinite(ray.clearance_m) && ray.clearance_m >= 0;
}

static bool physics_is_valid_sphere(const physics_overlaps_t *out, physics_sphere_t sphere)
{
    return out != NULL && (out->bodies != NULL || out->capacity == 0) &&
           physics_is_finite(sphere.center) && isfinite(sphere.radius_m) && sphere.radius_m >= 0;
}

static bool physics_is_ignored(nn_ref_t ref, nn_ref_t ignore)
{
    return ref.slot == ignore.slot && ref.generation == ignore.generation;
}

static physics_body_t physics_restore_shape(const physics_collider_t *collider)
{
    assert(collider != NULL);
    return (physics_body_t){
        .occupied = true,
        .shape = collider->shape, .radius_m = collider->radius_m, .half_m = collider->half_m
    };
}

static bool physics_is_valid_history(const physics_history_t *history)
{
    return history && history->frames && history->capacity <= SIZE_MAX / sizeof(physics_frame_t) &&
           history->latest < history->capacity && history->count <= history->capacity &&
           (!history->count || history->count - 1 <= history->tick);
}

static const physics_frame_t *physics_select_frame(const physics_history_t *history,
                                                   uint64_t *selected, uint64_t tick)
{
    assert(selected != NULL);
    if (!physics_is_valid_history(history) || !history->count || tick > history->tick)
        return NULL;
    uint64_t age = history->tick - tick;
    if (age >= history->count)
        age = history->count - 1;
    size_t index = (history->latest + history->capacity - (size_t)age) % history->capacity;
    const physics_frame_t *frame = &history->frames[index];
    *selected = history->tick - age;
    return frame->count <= PHYSICS_MAX_BODIES ? frame : NULL;
}

static bool physics_is_valid_overlap(const physics_overlaps_t *out,
                                      const physics_world_t *world, physics_sphere_t sphere)
{
    return world && world->scene && world->count <= PHYSICS_MAX_BODIES &&
           physics_is_valid_sphere(out, sphere);
}

static physics_status_t physics_collect_matches(physics_matches_t *matches,
                                                const physics_world_t *world,
                                                physics_sphere_t sphere)
{
    assert(matches != NULL && matches->count == 0);
    assert(world != NULL && world->scene != NULL && world->count <= PHYSICS_MAX_BODIES);
    const scene_t *scene = world->scene;
    for (size_t i = 0; i < world->count; i++) {
        const physics_body_t *body = &world->bodies[i];
        if (!body->occupied)
            continue;
        size_t node = NN_NONE;
        if (scene_resolve_ref(scene, &node, body->node) != SCENE_OK)
            return PHYSICS_ERR_SCENE;
        if (node != sphere.ignore_node &&
            physics_touches(sphere, body, mat_translation(scene->nodes[node].world)))
            matches->slots[matches->count++] = i;
    }
    return PHYSICS_OK;
}

static void physics_append_match(physics_overlaps_t *out, nn_ref_t ref)
{
    assert(out != NULL && (out->bodies != NULL || out->capacity == 0));
    if (out->count < out->capacity)
        out->bodies[out->count] = ref;
    ++out->count;
}

static physics_status_t physics_overlap_status(const physics_overlaps_t *out)
{
    assert(out != NULL);
    return out->count > out->capacity ? PHYSICS_ERR_FULL : PHYSICS_OK;
}

static physics_status_t physics_hit_at(physics_segment_hit_t *out, const physics_world_t *world,
                                       const scene_t *poses, physics_ray_t ray)
{
    if (!physics_is_valid_cast(out, world, poses, ray))
        return PHYSICS_ERR_ARG;
    physics_cast_t cast = physics_start_cast(ray);
    physics_status_t status = physics_find_closest(&cast, world, poses);
    if (status == PHYSICS_OK)
        physics_publish_hit(out, &cast);
    return status;
}

static bool physics_is_valid_cast(const physics_segment_hit_t *out, const physics_world_t *world,
                                  const scene_t *poses, physics_ray_t ray)
{
    return out && world && poses && world->count <= PHYSICS_MAX_BODIES &&
           physics_is_valid_ray(ray);
}

static physics_status_t physics_find_closest(physics_cast_t *cast,
                                             const physics_world_t *world, const scene_t *poses)
{
    assert(cast != NULL && world != NULL && poses != NULL);
    for (size_t i = 0; i < world->count; i++) {
        const physics_body_t *body = &world->bodies[i];
        if (!body->occupied || (cast->ray.ignore_triggers && body->trigger))
            continue;
        physics_status_t status = physics_consider(cast, poses, body, i);
        if (status != PHYSICS_OK)
            return status;
    }
    return PHYSICS_OK;
}

static void physics_publish_hit(physics_segment_hit_t *out, const physics_cast_t *cast)
{
    assert(out != NULL && cast != NULL && cast->closest >= 0 && cast->closest <= 1);
    *out = cast->hit;
    if (nn_ref_is_none(out->body))
        return;
    double t = cast->closest;
    physics_ray_t ray = cast->ray;
    if (t == 0)
        out->normal = physics_unit(-ray.delta.x, -ray.delta.y, -ray.delta.z);
    out->fraction = (float)t;
    out->point = vec_make((float)(ray.start.x + t * ray.delta.x),
                          (float)(ray.start.y + t * ray.delta.y),
                          (float)(ray.start.z + t * ray.delta.z));
}

static bool physics_is_finite(vec3_t v)
{
    return isfinite(v.x) && isfinite(v.y) && isfinite(v.z);
}

static physics_status_t physics_consider(physics_cast_t *cast, const scene_t *poses,
                                         const physics_body_t *body, size_t slot)
{
    assert(cast != NULL && poses != NULL && body->occupied);
    size_t node = NN_NONE;
    if (scene_resolve_ref(poses, &node, body->node) != SCENE_OK)
        return PHYSICS_ERR_SCENE;
    if (node == cast->ray.ignore_node)
        return PHYSICS_OK;
    vec3_t center = mat_translation(poses->nodes[node].world);
    nn_ref_t ref = { .slot = slot, .generation = body->generation };
    physics_test_shape(cast, body, center, ref);
    return PHYSICS_OK;
}

static void physics_test_shape(physics_cast_t *cast, const physics_body_t *body,
                               vec3_t center, nn_ref_t ref)
{
    assert(cast && body && body->occupied);
    physics_interval_t interval = { .leave = 1 };
    if (!physics_find_hit(&interval, cast->ray, body, center))
        return;
    if (interval.enter >= cast->closest && !nn_ref_is_none(cast->hit.body))
        return;
    cast->closest = interval.enter;
    cast->hit.body = ref;
    cast->hit.normal = interval.normal;
}

static vec3_t physics_unit(double x, double y, double z)
{
    double length = sqrt(x * x + y * y + z * z);
    if (length == 0)
        return vec_up();
    return vec_make((float)(x / length), (float)(y / length), (float)(z / length));
}

static bool physics_clip(physics_interval_t *interval, physics_slab_t slab, vec3_t axis)
{
    assert(interval != NULL);
    if (slab.delta == 0)
        return fabs(slab.start) <= slab.half;
    double a = (-slab.half - slab.start) / slab.delta;
    double b = (slab.half - slab.start) / slab.delta;
    double enter = fmin(a, b);
    if (enter > interval->enter) {
        interval->enter = enter;
        interval->normal = slab.delta > 0 ? vec_scale(axis, -1) : axis;
    }
    interval->leave = fmin(interval->leave, fmax(a, b));
    return interval->enter <= interval->leave;
}

static bool physics_find_hit(physics_interval_t *interval, physics_ray_t ray,
                             const physics_body_t *body, vec3_t center)
{
    assert(interval != NULL && body != NULL && body->occupied);
    double x = (double)ray.start.x - center.x;
    double y = (double)ray.start.y - center.y;
    double z = (double)ray.start.z - center.z;
    double dx = ray.delta.x;
    double dy = ray.delta.y;
    double dz = ray.delta.z;
    double padding = ray.clearance_m;
    /* The projected travel must reach every padded slab. Allow for rounding the
     * relative start and both sums so borderline casts reach the exact test. */
    vec3_t half = body->half_m;
    if (body->shape != PHYSICS_SHAPE_AABB)
        half = vec_make(body->radius_m, body->radius_m, body->radius_m);
    if (fabs(x) > PHYSICS_TRAVEL_GUARD * (half.x + padding + fabs(dx)) ||
        fabs(y) > PHYSICS_TRAVEL_GUARD * (half.y + padding + fabs(dy)) ||
        fabs(z) > PHYSICS_TRAVEL_GUARD * (half.z + padding + fabs(dz)))
        return false;
    if (body->shape == PHYSICS_SHAPE_AABB) {
        physics_slab_t a = {.start = x, .delta = dx, .half = half.x + padding};
        physics_slab_t b = {.start = y, .delta = dy, .half = half.y + padding};
        physics_slab_t c = {.start = z, .delta = dz, .half = half.z + padding};
        return physics_clip(interval, a, (vec3_t){.x = 1}) &&
               physics_clip(interval, b, (vec3_t){.y = 1}) &&
               physics_clip(interval, c, (vec3_t){.z = 1});
    }
    physics_offset_t start = {.x = x, .y = y, .z = z};
    double radius = body->radius_m + padding;
    double t = physics_sphere_entry(start, ray.delta, radius);
    if (t < 0 || t > 1)
        return false;
    interval->enter = t;
    if (t > 0)
        interval->normal = radius == 0 ? physics_unit(-dx, -dy, -dz)
                                       : physics_unit(x + t * dx, y + t * dy, z + t * dz);
    return true;
}

static double physics_sphere_entry(physics_offset_t start, vec3_t delta, double radius)
{
    double dx = delta.x;
    double dy = delta.y;
    double dz = delta.z;
    double squared = radius * radius;
    double c = start.x * start.x + start.y * start.y + start.z * start.z - squared;
    if (c <= 0)
        return 0;
    double a = dx * dx + dy * dy + dz * dz;
    double b = start.x * dx + start.y * dy + start.z * dz;
    if (a == 0 || b >= 0)
        return PHYSICS_SPHERE_MISS;
    /* The cross product avoids subtracting large nearly equal squares on long casts.
     * Use the conjugate quadratic root to avoid cancellation near the surface. */
    double u = start.y * dz - start.z * dy;
    double v = start.z * dx - start.x * dz;
    double w = start.x * dy - start.y * dx;
    double limit = a * squared;
    double disc = limit - (u * u + v * v + w * w);
    /* Recheck near cancellation or at the endpoint. The guard never inflates the sphere. */
    double guard = PHYSICS_DISCRIMINANT_ERROR * limit;
    if (disc < -guard)
        return PHYSICS_SPHERE_MISS;
    if (disc <= guard || -b >= a) {
        double t = -b >= a ? 1 : -b / a;
        double gap = physics_nearest_gap(start, delta, t, squared);
        if (gap <= 0)
            return gap == 0 ? t : PHYSICS_SPHERE_MISS;
        double slope = b + t * a;
        disc = slope * slope + a * gap;
    }
    return c / (-b + sqrt(disc));
}

static double physics_nearest_gap(physics_offset_t start, vec3_t delta, double t, double squared)
{
    double x = start.x + t * delta.x;
    double y = start.y + t * delta.y;
    double z = start.z + t * delta.z;
    return squared - (x * x + y * y + z * z);
}

static bool physics_touches(physics_sphere_t sphere, const physics_body_t *body, vec3_t center)
{
    double x = (double)sphere.center.x - center.x;
    double y = (double)sphere.center.y - center.y;
    double z = (double)sphere.center.z - center.z;
    double radius = sphere.radius_m;
    if (body->shape == PHYSICS_SHAPE_AABB) {
        x = fmax(0, fabs(x) - body->half_m.x);
        y = fmax(0, fabs(y) - body->half_m.y);
        z = fmax(0, fabs(z) - body->half_m.z);
    } else {
        radius += body->radius_m;
    }
    return x * x + y * y + z * z <= radius * radius;
}
