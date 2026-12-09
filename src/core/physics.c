/* physics.c: owns root-body integration, terrain contact, and pair response. */

#include <assert.h>
#include <math.h>
#include <stddef.h>

#include "nn3d/id.h"
#include "nn3d/physics.h"

enum { PHYSICS_SOLVE_ITERS = 4 };

static const float PHYSICS_GRAVITY_MPS2 = -9.81f;
static const float PHYSICS_SLOP_M = 0.01f;
static const float PHYSICS_GAP_MIN = 0.0001f;
static const float PHYSICS_NORMAL_Y_MIN = 0.2f;
static const float PHYSICS_GROUND_Y = 0.5f;
static const float PHYSICS_ACCEL_MIN = 0.05f;
static const float PHYSICS_DAMP = 4.0f;
static const float PHYSICS_FRICTION_MEAN = 0.5f;

/* Propagates any non-OK status. Permitted only in functions that acquire nothing. */
#define PHYSICS_TRY(expr)                         \
    do {                                          \
        physics_status_t physics_try_s_ = (expr); \
        if (physics_try_s_ != PHYSICS_OK)         \
            return physics_try_s_;                \
    } while (0)

typedef struct {
    vec3_t normal;
    float penetration_m;
} physics_hit_t;

typedef struct {
    float overlap;
    vec3_t normal;
} physics_axis_t;

/* Finds the first vacancy or the append position. */
static size_t physics_find_free_slot(const physics_world_t *world);

/* Excludes trailing vacancies from the iteration range. */
static void physics_trim_slots(physics_world_t *world);

/* Rejects a NULL world or a body index past the end. */
static physics_status_t physics_validate_body(const physics_world_t *world, size_t body);

/* Rejects a step that cannot run. */
static physics_status_t physics_validate_step(const physics_world_t *world, float dt_s);

/* Copies root positions out of the scene. Fails when a body is not a root. */
static physics_status_t physics_pull(const physics_world_t *world, vec3_t *positions);

/* Writes positions back onto root nodes. */
static physics_status_t physics_push(physics_world_t *world, const vec3_t *positions);

/* Integrates every body. */
static void physics_integrate_all(physics_world_t *world, vec3_t *positions, float dt_s);

/* Integrates one body. Clears its acceleration. */
static void physics_integrate_body(physics_body_t *body, vec3_t *position, vec3_t gravity,
                                   float dt_s);

/* Limits horizontal speed when the body asks for a cap. */
static void physics_clamp_horizontal(physics_body_t *body);

/* Damps horizontal speed while coasting on the ground. */
static void physics_damp_ground(physics_body_t *body, float dt_s);

/* Resolves every body against the heightfield. NULL terrain skips this. */
static void physics_terrain_all(physics_world_t *world, vec3_t *positions,
                                const terrain_t *terrain);

/* Pushes one body out of the heightfield along the surface normal. */
static void physics_resolve_terrain(physics_body_t *body, vec3_t *position,
                                    const terrain_t *terrain);

/* Lowest point of the shape. */
static float physics_bottom(vec3_t position, const physics_body_t *body);

/* Solves pair contacts for a fixed iteration count. */
static void physics_solve_all(physics_world_t *world, vec3_t *positions);

/* One Jacobi pass over unique pairs. */
static void physics_solve_pass(physics_world_t *world, vec3_t *positions);

/* Separates one overlapping pair and applies an impulse. */
static void physics_solve_pair(physics_body_t *a, vec3_t *pos_a, physics_body_t *b, vec3_t *pos_b);

/* True when the shapes overlap. Normal points from A toward B. */
static bool physics_contact(const physics_body_t *a, vec3_t pos_a,
                            const physics_body_t *b, vec3_t pos_b, physics_hit_t *out);

/* Sphere versus sphere. */
static bool physics_sphere_sphere(const physics_body_t *a, vec3_t pos_a,
                                  const physics_body_t *b, vec3_t pos_b, physics_hit_t *out);

/* AABB versus AABB. */
static bool physics_aabb_aabb(const physics_body_t *a, vec3_t pos_a,
                              const physics_body_t *b, vec3_t pos_b, physics_hit_t *out);

/* Sphere A versus AABB B. */
static bool physics_sphere_aabb(const physics_body_t *sphere, vec3_t pos_sphere,
                                const physics_body_t *box, vec3_t pos_box, physics_hit_t *out);

/* Sphere center inside the box. */
static bool physics_sphere_inside(vec3_t local, vec3_t half, float radius_m, physics_hit_t *out);

/* One separating axis. Positive normal follows the sign of delta. */
static physics_axis_t physics_overlap_axis(float delta, float reach, vec3_t positive);

/* Picks the shallowest overlapping axis. */
static physics_hit_t physics_shallowest(physics_axis_t x, physics_axis_t y, physics_axis_t z);

/* Moves the pair apart along normal. */
static void physics_separate(const physics_body_t *a, vec3_t *pos_a,
                             const physics_body_t *b, vec3_t *pos_b,
                             vec3_t normal, float penetration_m);

/* Applies a normal impulse. Restitution is already combined. */
static void physics_apply_impulse(physics_body_t *a, physics_body_t *b,
                                  vec3_t normal, float restitution);

/* Removes a fraction of the tangential relative velocity. */
static void physics_apply_friction(physics_body_t *a, physics_body_t *b, vec3_t normal);

/* Marks the upper body as grounded when the normal is mostly vertical. */
static void physics_mark_ground(physics_body_t *a, physics_body_t *b, vec3_t normal);

static physics_status_t physics_validate_body(const physics_world_t *world, size_t body)
{
    if (world == NULL || world->scene == NULL)
        return PHYSICS_ERR_ARG;
    if (body >= world->count || !world->bodies[body].occupied)
        return PHYSICS_ERR_BOUNDS;
    return PHYSICS_OK;
}

static physics_status_t physics_validate_step(const physics_world_t *world, float dt_s)
{
    if (world == NULL || world->scene == NULL)
        return PHYSICS_ERR_ARG;
    if (dt_s <= 0.0f)
        return PHYSICS_ERR_ARG;
    return PHYSICS_OK;
}

static physics_status_t physics_pull(const physics_world_t *world, vec3_t *positions)
{
    size_t idx = 0;

    assert(positions != NULL);
    for (idx = 0; idx < world->count; idx++) {
        const scene_t *scene = world->scene;
        const physics_body_t *body = &world->bodies[idx];
        const scene_node_t *node = NULL;

        if (!body->occupied)
            continue;
        if (body->node >= scene->count || !scene->nodes[body->node].occupied)
            return PHYSICS_ERR_SCENE;
        node = &scene->nodes[body->node];
        if (!nn_is_none(node->parent))
            return PHYSICS_ERR_SCENE;
        positions[idx] = node->position;
    }
    return PHYSICS_OK;
}

static physics_status_t physics_push(physics_world_t *world, const vec3_t *positions)
{
    size_t idx = 0;

    for (idx = 0; idx < world->count; idx++) {
        if (!world->bodies[idx].occupied)
            continue;
        scene_status_t status = scene_set_position(world->scene, world->bodies[idx].node,
                                                   positions[idx]);

        if (status != SCENE_OK)
            return PHYSICS_ERR_SCENE;
    }
    return PHYSICS_OK;
}

static void physics_damp_ground(physics_body_t *body, float dt_s)
{
    float keep = 0.0f;

    assert(body != NULL);
    if (!body->on_ground)
        return;
    if (vec_length(body->accel_mps2) >= PHYSICS_ACCEL_MIN)
        return;
    keep = 1.0f / (1.0f + PHYSICS_DAMP * dt_s);
    body->velocity_mps.x *= keep;
    body->velocity_mps.z *= keep;
}

static void physics_clamp_horizontal(physics_body_t *body)
{
    vec3_t horizontal = body->velocity_mps;
    float speed = 0.0f;

    horizontal.y = 0.0f;
    if (body->max_horizontal_mps <= 0.0f)
        return;
    speed = vec_length(horizontal);
    if (speed <= body->max_horizontal_mps)
        return;
    horizontal = vec_scale(horizontal, body->max_horizontal_mps / speed);
    body->velocity_mps.x = horizontal.x;
    body->velocity_mps.z = horizontal.z;
    assert(vec_length(horizontal) <= body->max_horizontal_mps + PHYSICS_SLOP_M);
}

static void physics_integrate_body(physics_body_t *body, vec3_t *position, vec3_t gravity,
                                   float dt_s)
{
    vec3_t accel = vec_zero();
    bool grounded = false;

    assert(body != NULL);
    assert(position != NULL);
    assert(dt_s > 0.0f);
    if (body->inverse_mass <= 0.0f) {
        body->velocity_mps = vec_zero();
        body->accel_mps2 = vec_zero();
        assert(body->inverse_mass == 0.0f);
        return;
    }
    grounded = body->on_ground;
    physics_damp_ground(body, dt_s);
    accel = vec_add(body->accel_mps2, gravity);
    if (grounded && accel.y < 0.0f)
        accel.y = 0.0f;
    body->on_ground = false;
    body->velocity_mps = vec_add(body->velocity_mps, vec_scale(accel, dt_s));
    physics_clamp_horizontal(body);
    *position = vec_add(*position, vec_scale(body->velocity_mps, dt_s));
    body->accel_mps2 = vec_zero();
}

static void physics_integrate_all(physics_world_t *world, vec3_t *positions, float dt_s)
{
    size_t idx = 0;

    for (idx = 0; idx < world->count; idx++) {
        if (world->bodies[idx].occupied)
            physics_integrate_body(&world->bodies[idx], &positions[idx], world->gravity_mps2, dt_s);
    }
}

static float physics_bottom(vec3_t position, const physics_body_t *body)
{
    if (body->shape == PHYSICS_SHAPE_AABB)
        return position.y - body->half_m.y;
    return position.y - body->radius_m;
}

static void physics_resolve_terrain(physics_body_t *body, vec3_t *position,
                                    const terrain_t *terrain)
{
    float ground = 0.0f;
    vec3_t normal = vec_up();
    float sink = 0.0f;
    float into = 0.0f;

    if (terrain_height(terrain, &ground, position->x, position->z) != TERRAIN_OK)
        return;
    if (terrain_normal(terrain, &normal, position->x, position->z) != TERRAIN_OK)
        return;
    sink = ground - physics_bottom(*position, body);
    if (sink <= 0.0f) {
        if (sink >= -PHYSICS_SLOP_M && body->velocity_mps.y <= 0.0f)
            body->on_ground = true;
        return;
    }
    if (normal.y < PHYSICS_NORMAL_Y_MIN) {
        position->y += sink;
        if (body->velocity_mps.y < 0.0f)
            body->velocity_mps.y = 0.0f;
        body->on_ground = true;
        return;
    }
    *position = vec_add(*position, vec_scale(normal, sink / normal.y));
    into = vec_dot(body->velocity_mps, normal);
    if (into < 0.0f)
        body->velocity_mps = vec_sub(body->velocity_mps, vec_scale(normal, into));
    body->on_ground = true;
    assert(physics_bottom(*position, body) + PHYSICS_SLOP_M >= ground - PHYSICS_SLOP_M);
}

static void physics_terrain_all(physics_world_t *world, vec3_t *positions,
                                const terrain_t *terrain)
{
    size_t idx = 0;

    if (terrain == NULL)
        return;
    for (idx = 0; idx < world->count; idx++) {
        if (world->bodies[idx].occupied)
            physics_resolve_terrain(&world->bodies[idx], &positions[idx], terrain);
    }
}

static physics_axis_t physics_overlap_axis(float delta, float reach, vec3_t positive)
{
    physics_axis_t axis;

    axis.overlap = reach - fabsf(delta);
    axis.normal = delta >= 0.0f ? positive : vec_scale(positive, -1.0f);
    return axis;
}

static physics_hit_t physics_shallowest(physics_axis_t x, physics_axis_t y, physics_axis_t z)
{
    physics_hit_t hit;

    hit.normal = x.normal;
    hit.penetration_m = x.overlap;
    if (y.overlap < hit.penetration_m) {
        hit.normal = y.normal;
        hit.penetration_m = y.overlap;
    }
    if (z.overlap < hit.penetration_m) {
        hit.normal = z.normal;
        hit.penetration_m = z.overlap;
    }
    return hit;
}

static bool physics_sphere_sphere(const physics_body_t *a, vec3_t pos_a,
                                  const physics_body_t *b, vec3_t pos_b, physics_hit_t *out)
{
    vec3_t delta = vec_sub(pos_b, pos_a);
    float dist = vec_length(delta);
    float need = a->radius_m + b->radius_m;

    if (dist >= need)
        return false;
    if (dist <= PHYSICS_GAP_MIN) {
        out->normal = vec_up();
        out->penetration_m = need;
        return true;
    }
    out->normal = vec_scale(delta, 1.0f / dist);
    out->penetration_m = need - dist;
    return true;
}

static bool physics_aabb_aabb(const physics_body_t *a, vec3_t pos_a,
                              const physics_body_t *b, vec3_t pos_b, physics_hit_t *out)
{
    vec3_t delta = vec_sub(pos_b, pos_a);
    vec3_t reach = vec_add(a->half_m, b->half_m);
    physics_axis_t x = physics_overlap_axis(delta.x, reach.x, vec_make(1.0f, 0.0f, 0.0f));
    physics_axis_t y = physics_overlap_axis(delta.y, reach.y, vec_up());
    physics_axis_t z = physics_overlap_axis(delta.z, reach.z, vec_make(0.0f, 0.0f, 1.0f));

    if (x.overlap <= 0.0f || y.overlap <= 0.0f || z.overlap <= 0.0f)
        return false;
    *out = physics_shallowest(x, y, z);
    return true;
}

static bool physics_sphere_inside(vec3_t local, vec3_t half, float radius_m, physics_hit_t *out)
{
    float px = half.x - fabsf(local.x);
    float py = half.y - fabsf(local.y);
    float pz = half.z - fabsf(local.z);
    vec3_t exit = vec_make(1.0f, 0.0f, 0.0f);
    float depth = px;

    if (local.x < 0.0f)
        exit = vec_make(-1.0f, 0.0f, 0.0f);
    if (py < depth) {
        depth = py;
        exit = local.y >= 0.0f ? vec_up() : vec_scale(vec_up(), -1.0f);
    }
    if (pz < depth) {
        depth = pz;
        exit = local.z >= 0.0f ? vec_make(0.0f, 0.0f, 1.0f) : vec_make(0.0f, 0.0f, -1.0f);
    }
    out->normal = vec_scale(exit, -1.0f);
    out->penetration_m = depth + radius_m;
    return true;
}

static bool physics_sphere_aabb(const physics_body_t *sphere, vec3_t pos_sphere,
                                const physics_body_t *box, vec3_t pos_box, physics_hit_t *out)
{
    vec3_t local = vec_sub(pos_sphere, pos_box);
    vec3_t clamped = vec_clamp(local, vec_scale(box->half_m, -1.0f), box->half_m);
    vec3_t closest = vec_add(pos_box, clamped);
    vec3_t delta = vec_sub(pos_sphere, closest);
    float dist = vec_length(delta);

    if (dist > sphere->radius_m)
        return false;
    if (dist <= PHYSICS_GAP_MIN)
        return physics_sphere_inside(local, box->half_m, sphere->radius_m, out);
    out->normal = vec_scale(delta, -1.0f / dist);
    out->penetration_m = sphere->radius_m - dist;
    return true;
}

static bool physics_contact(const physics_body_t *a, vec3_t pos_a,
                            const physics_body_t *b, vec3_t pos_b, physics_hit_t *out)
{
    if (a->shape == PHYSICS_SHAPE_SPHERE && b->shape == PHYSICS_SHAPE_SPHERE)
        return physics_sphere_sphere(a, pos_a, b, pos_b, out);
    if (a->shape == PHYSICS_SHAPE_AABB && b->shape == PHYSICS_SHAPE_AABB)
        return physics_aabb_aabb(a, pos_a, b, pos_b, out);
    if (a->shape == PHYSICS_SHAPE_SPHERE && b->shape == PHYSICS_SHAPE_AABB)
        return physics_sphere_aabb(a, pos_a, b, pos_b, out);
    if (a->shape == PHYSICS_SHAPE_AABB && b->shape == PHYSICS_SHAPE_SPHERE) {
        bool hit = physics_sphere_aabb(b, pos_b, a, pos_a, out);

        if (hit)
            out->normal = vec_scale(out->normal, -1.0f);
        return hit;
    }
    return false;
}

static void physics_separate(const physics_body_t *a, vec3_t *pos_a,
                             const physics_body_t *b, vec3_t *pos_b,
                             vec3_t normal, float penetration_m)
{
    float inv = a->inverse_mass + b->inverse_mass;
    float corrected = penetration_m - PHYSICS_SLOP_M;

    if (inv <= 0.0f || corrected <= 0.0f)
        return;
    *pos_a = vec_sub(*pos_a, vec_scale(normal, corrected * (a->inverse_mass / inv)));
    *pos_b = vec_add(*pos_b, vec_scale(normal, corrected * (b->inverse_mass / inv)));
}

static void physics_apply_impulse(physics_body_t *a, physics_body_t *b,
                                  vec3_t normal, float restitution)
{
    float inv = a->inverse_mass + b->inverse_mass;
    vec3_t relative = vec_sub(b->velocity_mps, a->velocity_mps);
    float into = vec_dot(relative, normal);
    float impulse = 0.0f;

    if (inv <= 0.0f || into >= 0.0f)
        return;
    impulse = -(1.0f + restitution) * into / inv;
    a->velocity_mps = vec_sub(a->velocity_mps, vec_scale(normal, impulse * a->inverse_mass));
    b->velocity_mps = vec_add(b->velocity_mps, vec_scale(normal, impulse * b->inverse_mass));
}

static void physics_apply_friction(physics_body_t *a, physics_body_t *b, vec3_t normal)
{
    float inv = a->inverse_mass + b->inverse_mass;
    vec3_t relative = vec_sub(b->velocity_mps, a->velocity_mps);
    vec3_t tangent = vec_sub(relative, vec_scale(normal, vec_dot(relative, normal)));
    float keep = 1.0f - PHYSICS_FRICTION_MEAN * (a->friction + b->friction);
    vec3_t removed = vec_zero();

    if (inv <= 0.0f)
        return;
    if (keep < 0.0f)
        keep = 0.0f;
    removed = vec_scale(tangent, 1.0f - keep);
    a->velocity_mps = vec_add(a->velocity_mps, vec_scale(removed, a->inverse_mass / inv));
    b->velocity_mps = vec_sub(b->velocity_mps, vec_scale(removed, b->inverse_mass / inv));
}

static void physics_mark_ground(physics_body_t *a, physics_body_t *b, vec3_t normal)
{
    if (normal.y >= PHYSICS_GROUND_Y)
        b->on_ground = true;
    if (normal.y <= -PHYSICS_GROUND_Y)
        a->on_ground = true;
}

static void physics_solve_pair(physics_body_t *a, vec3_t *pos_a, physics_body_t *b, vec3_t *pos_b)
{
    physics_hit_t hit;
    float restitution = a->restitution < b->restitution ? a->restitution : b->restitution;

    if (!physics_contact(a, *pos_a, b, *pos_b, &hit))
        return;
    physics_separate(a, pos_a, b, pos_b, hit.normal, hit.penetration_m);
    physics_apply_impulse(a, b, hit.normal, restitution);
    physics_apply_friction(a, b, hit.normal);
    physics_mark_ground(a, b, hit.normal);
}

static void physics_solve_pass(physics_world_t *world, vec3_t *positions)
{
    size_t i = 0;

    for (i = 0; i < world->count; i++) {
        if (!world->bodies[i].occupied)
            continue;

        for (size_t j = i + 1; j < world->count; j++) {
            if (!world->bodies[j].occupied)
                continue;
            physics_solve_pair(&world->bodies[i], &positions[i],
                               &world->bodies[j], &positions[j]);
        }
    }
}

static void physics_solve_all(physics_world_t *world, vec3_t *positions)
{
    size_t iter = 0;

    for (iter = 0; iter < (size_t)PHYSICS_SOLVE_ITERS; iter++)
        physics_solve_pass(world, positions);
}

physics_status_t physics_init(physics_world_t *world, scene_t *scene)
{
    if (world == NULL || scene == NULL)
        return PHYSICS_ERR_ARG;
    world->scene = scene;
    world->count = 0;
    world->gravity_mps2 = vec_make(0.0f, PHYSICS_GRAVITY_MPS2, 0.0f);
    return PHYSICS_OK;
}

physics_status_t physics_add(physics_world_t *world, size_t *out_body, physics_desc_t desc)
{
    if (world == NULL || out_body == NULL)
        return PHYSICS_ERR_ARG;
    if (nn_is_none(desc.node) || desc.inverse_mass < 0.0f)
        return PHYSICS_ERR_ARG;
    size_t slot = physics_find_free_slot(world);
    if (slot == PHYSICS_MAX_BODIES)
        return PHYSICS_ERR_FULL;
    physics_body_t *body = &world->bodies[slot];
    body->occupied = true;
    body->node = desc.node;
    body->shape = desc.shape;
    body->radius_m = desc.radius_m;
    body->half_m = desc.half_m;
    body->velocity_mps = vec_zero();
    body->accel_mps2 = vec_zero();
    body->inverse_mass = desc.inverse_mass;
    body->restitution = desc.restitution;
    body->friction = desc.friction;
    body->max_horizontal_mps = desc.max_horizontal_mps;
    body->on_ground = false;
    *out_body = slot;
    if (slot == world->count)
        world->count++;
    return PHYSICS_OK;
}

physics_status_t physics_remove(physics_world_t *world, size_t body)
{
    PHYSICS_TRY(physics_validate_body(world, body));
    assert(world->bodies[body].occupied);
    world->bodies[body].occupied = false;
    physics_trim_slots(world);
    return PHYSICS_OK;
}

physics_status_t physics_set_accel(physics_world_t *world, size_t body, vec3_t accel_mps2)
{
    PHYSICS_TRY(physics_validate_body(world, body));
    world->bodies[body].accel_mps2 = accel_mps2;
    return PHYSICS_OK;
}

physics_status_t physics_set_velocity(physics_world_t *world, size_t body, vec3_t velocity_mps)
{
    PHYSICS_TRY(physics_validate_body(world, body));
    world->bodies[body].velocity_mps = velocity_mps;
    return PHYSICS_OK;
}

physics_status_t physics_velocity(const physics_world_t *world, vec3_t *out_velocity, size_t body)
{
    PHYSICS_TRY(physics_validate_body(world, body));
    if (out_velocity == NULL)
        return PHYSICS_ERR_ARG;
    *out_velocity = world->bodies[body].velocity_mps;
    return PHYSICS_OK;
}

physics_status_t physics_grounded(const physics_world_t *world, bool *out_grounded, size_t body)
{
    PHYSICS_TRY(physics_validate_body(world, body));
    if (out_grounded == NULL)
        return PHYSICS_ERR_ARG;
    *out_grounded = world->bodies[body].on_ground;
    return PHYSICS_OK;
}

physics_status_t physics_step(physics_world_t *world, const terrain_t *terrain, float dt_s)
{
    vec3_t positions[PHYSICS_MAX_BODIES];

    PHYSICS_TRY(physics_validate_step(world, dt_s));
    PHYSICS_TRY(physics_pull(world, positions));
    physics_integrate_all(world, positions, dt_s);
    physics_terrain_all(world, positions, terrain);
    physics_solve_all(world, positions);
    return physics_push(world, positions);
}

static size_t physics_find_free_slot(const physics_world_t *world)
{
    assert(world != NULL && world->count <= PHYSICS_MAX_BODIES);
    size_t slot = 0;
    while (slot < world->count && world->bodies[slot].occupied)
        slot++;
    return slot;
}

static void physics_trim_slots(physics_world_t *world)
{
    assert(world != NULL && world->count <= PHYSICS_MAX_BODIES);
    while (world->count > 0 && !world->bodies[world->count - 1].occupied)
        world->count--;
}
