/* camera.c: owns chase-boom and free-camera poses. Forward is local -Z. */

#include <assert.h>
#include <math.h>

#include "nn3d/camera.h"
#include "nn3d/id.h"

enum { CAMERA_TERRAIN_SAMPLES = 128 };
static const float CAMERA_CLEARANCE_M = 0.12f;

typedef struct {
    vec3_t start;
    vec3_t delta;
} camera_ray_t;

/* Propagates any non-OK status. Permitted only in functions that acquire nothing. */
#define CAMERA_TRY(expr)                        \
    do {                                        \
        camera_status_t camera_try_s_ = (expr); \
        if (camera_try_s_ != CAMERA_OK)         \
            return camera_try_s_;               \
    } while (0)

/* Maps a scene status into CAMERA_ERR_SCENE. */
static camera_status_t camera_from_scene(scene_status_t status);

/* Maps a mat status into a camera status. */
static camera_status_t camera_from_mat(mat_status_t status);

/* Writes the chase local matrix from the boom. */
static camera_status_t camera_write_chase(camera_t *camera, scene_t *scene, float fraction);

/* Fraction before the first sampled terrain obstruction. */
static camera_status_t camera_ground_limit(float *limit, camera_ray_t ray,
                                           const terrain_t *terrain);

/* Clips to colliders other than the followed root. */
static void camera_body_limit(float *limit, camera_ray_t ray, const physics_world_t *world,
                              size_t follow);

/* Clips a ray to a box slab. False if its entry/exit interval is empty. */
static bool camera_slab(float interval[2], float start, float delta, float half);

/* Fraction of the ray before a body, or one when clear. */
static float camera_hit(camera_ray_t ray, const physics_body_t *body, vec3_t center);

/* True when the lens and the boom limits describe a usable camera. */
static bool camera_cfg_is_valid(camera_cfg_t cfg);

vec3_t camera_boom(float boom_rad, float distance_m, float height_m)
{
    float lift = sinf(boom_rad) * distance_m + height_m;
    float back = cosf(boom_rad) * distance_m;

    return vec_make(0.0f, lift, back);
}

vec3_t camera_euler_from_forward(vec3_t forward)
{
    vec3_t unit = vec_normalize(forward);
    float pitch = asinf(vec_clampf(unit.y, -1.0f, 1.0f));
    float yaw = atan2f(-unit.x, -unit.z);

    return vec_make(pitch, yaw, 0.0f);
}

camera_status_t camera_init(camera_t *camera, camera_cfg_t cfg)
{
    if (camera == NULL || !camera_cfg_is_valid(cfg))
        return CAMERA_ERR_ARG;

    *camera = (camera_t){
        .cfg = cfg,
        .node = NN_NONE,
        .follow = NN_NONE,
        .boom_rad = cfg.chase.boom_min_rad
    };
    return CAMERA_OK;
}

camera_status_t camera_attach(camera_t *camera, scene_t *scene, size_t camera_node, size_t follow)
{
    if (camera == NULL || scene == NULL)
        return CAMERA_ERR_ARG;
    if (nn_is_none(camera_node) || nn_is_none(follow))
        return CAMERA_ERR_ARG;

    camera->node = camera_node;
    camera->follow = follow;
    CAMERA_TRY(camera_from_scene(scene_set_parent(scene, camera_node, follow)));
    CAMERA_TRY(camera_from_scene(scene_set_pose(scene, camera_node, SCENE_POSE_MANUAL)));
    return camera_write_chase(camera, scene, 1);
}

camera_status_t camera_detach(camera_t *camera, scene_t *scene)
{
    mat4_t world = mat_identity();

    if (camera == NULL || scene == NULL)
        return CAMERA_ERR_ARG;
    if (nn_is_none(camera->node))
        return CAMERA_ERR_ARG;

    CAMERA_TRY(camera_from_scene(scene_world(scene, &world, camera->node)));
    vec3_t position = mat_translation(world);
    vec3_t euler = camera_euler_from_forward(mat_forward(world));
    CAMERA_TRY(camera_from_scene(scene_set_parent(scene, camera->node, NN_NONE)));
    CAMERA_TRY(camera_from_scene(scene_set_pose(scene, camera->node, SCENE_POSE_TRS)));
    CAMERA_TRY(camera_from_scene(scene_set_position(scene, camera->node, position)));
    CAMERA_TRY(camera_from_scene(scene_set_euler(scene, camera->node, euler)));
    camera->follow = NN_NONE;
    return CAMERA_OK;
}

camera_status_t camera_add_boom(camera_t *camera, float delta_px)
{
    if (camera == NULL)
        return CAMERA_ERR_ARG;

    camera_chase_t chase = camera->cfg.chase;
    camera->boom_rad = vec_clampf(camera->boom_rad + delta_px * chase.boom_per_px,
                                  chase.boom_min_rad, chase.boom_max_rad);
    return CAMERA_OK;
}

camera_status_t camera_update(camera_t *camera, scene_t *scene)
{
    if (camera == NULL || scene == NULL)
        return CAMERA_ERR_ARG;
    if (nn_is_none(camera->node))
        return CAMERA_ERR_ARG;
    if (nn_is_none(camera->follow))
        return CAMERA_OK;
    return camera_write_chase(camera, scene, 1);
}

camera_status_t camera_update_obstructed(camera_t *camera, scene_t *scene,
                                         const terrain_t *terrain, const physics_world_t *world)
{
    if (camera == NULL || scene == NULL || nn_is_none(camera->node))
        return CAMERA_ERR_ARG;
    if (world != NULL && world->scene != scene)
        return CAMERA_ERR_ARG;
    if (nn_is_none(camera->follow))
        return CAMERA_OK;
    mat4_t parent = mat_identity();
    CAMERA_TRY(camera_from_scene(scene_world(scene, &parent, camera->follow)));
    camera_chase_t chase = camera->cfg.chase;
    vec3_t boom = camera_boom(camera->boom_rad, chase.distance_m, chase.height_m);
    vec3_t target = vec_make(0, chase.look_height_m, 0);
    camera_ray_t ray = { .start = mat_mul_point(parent, target),
                         .delta = mat_mul_dir(parent, vec_sub(boom, target)) };
    float limit = 1;
    if (terrain != NULL)
        CAMERA_TRY(camera_ground_limit(&limit, ray, terrain));
    if (world != NULL)
        camera_body_limit(&limit, ray, world, camera->follow);
    return camera_write_chase(camera, scene, limit);
}

camera_status_t camera_view(const camera_t *camera, const scene_t *scene, mat4_t *out_view)
{
    mat4_t world = mat_identity();

    if (camera == NULL || scene == NULL || out_view == NULL)
        return CAMERA_ERR_ARG;
    CAMERA_TRY(camera_from_scene(scene_world(scene, &world, camera->node)));
    return camera_from_mat(mat_rigid_inverse(out_view, world));
}

camera_status_t camera_projection(const camera_t *camera, mat4_t *out_projection, float aspect)
{
    if (camera == NULL || out_projection == NULL)
        return CAMERA_ERR_ARG;

    mat_perspective_t frustum = {
        .fov_y_rad = camera->cfg.lens.fov_y_rad,
        .aspect = aspect,
        .near_m = camera->cfg.lens.near_m,
        .far_m = camera->cfg.lens.far_m
    };
    return camera_from_mat(mat_perspective(out_projection, frustum));
}

static camera_status_t camera_from_scene(scene_status_t status)
{
    if (status != SCENE_OK)
        return CAMERA_ERR_SCENE;
    return CAMERA_OK;
}

static camera_status_t camera_from_mat(mat_status_t status)
{
    if (status == MAT_ERR_ARG)
        return CAMERA_ERR_ARG;
    if (status != MAT_OK)
        return CAMERA_ERR_DEGENERATE;
    return CAMERA_OK;
}

static camera_status_t camera_write_chase(camera_t *camera, scene_t *scene, float fraction)
{
    camera_chase_t chase = camera->cfg.chase;
    vec3_t boom = camera_boom(camera->boom_rad, chase.distance_m, chase.height_m);
    vec3_t target = vec_make(0.0f, chase.look_height_m, 0.0f);
    mat4_t local = mat_identity();

    assert(!nn_is_none(camera->node));
    CAMERA_TRY(camera_from_mat(mat_camera_world(&local, boom, target, vec_up())));
    vec3_t eye = vec_add(target, vec_scale(vec_sub(boom, target), fraction));
    local = mat_mul(mat_translate(vec_sub(eye, boom)), local);
    return camera_from_scene(scene_set_local(scene, camera->node, local));
}

static bool camera_cfg_is_valid(camera_cfg_t cfg)
{
    if (cfg.lens.fov_y_rad <= 0.0f || cfg.lens.near_m <= 0.0f)
        return false;
    if (cfg.lens.far_m <= cfg.lens.near_m)
        return false;
    return cfg.chase.boom_min_rad <= cfg.chase.boom_max_rad;
}

static camera_status_t camera_ground_limit(float *limit, camera_ray_t ray, const terrain_t *terrain)
{
    assert(limit != NULL);
    for (size_t idx = 1; idx <= CAMERA_TERRAIN_SAMPLES; idx++) {
        float fraction = (float)idx / (float)CAMERA_TERRAIN_SAMPLES;
        vec3_t point = vec_add(ray.start, vec_scale(ray.delta, fraction));
        float height = 0;
        if (terrain_height(terrain, &height, point.x, point.z) != TERRAIN_OK)
            return CAMERA_ERR_ARG;
        if (point.y <= height + CAMERA_CLEARANCE_M) {
            *limit = (float)(idx - 1) / (float)CAMERA_TERRAIN_SAMPLES;
            break;
        }
    }
    return CAMERA_OK;
}

static void camera_body_limit(float *limit, camera_ray_t ray, const physics_world_t *world,
                              size_t follow)
{
    assert(limit != NULL && world != NULL);
    for (size_t idx = 0; idx < world->count; idx++) {
        const physics_body_t *body = &world->bodies[idx];
        if (body->node == follow || nn_is_none(body->node))
            continue;
        vec3_t center = vec_zero();
        if (scene_world_position(world->scene, &center, body->node) == SCENE_OK)
            *limit = fminf(*limit, camera_hit(ray, body, center));
    }
}

static bool camera_slab(float interval[2], float start, float delta, float half)
{
    assert(interval != NULL);
    half += CAMERA_CLEARANCE_M;
    if (delta == 0)
        return fabsf(start) <= half;
    float a = (-half - start) / delta;
    float b = (half - start) / delta;
    interval[0] = fmaxf(interval[0], fminf(a, b));
    interval[1] = fminf(interval[1], fmaxf(a, b));
    return interval[0] <= interval[1];
}

static float camera_hit(camera_ray_t ray, const physics_body_t *body, vec3_t center)
{
    vec3_t local = vec_sub(ray.start, center);
    if (body->shape == PHYSICS_SHAPE_AABB) {
        float interval[2] = {0, 1};
        if (!camera_slab(interval, local.x, ray.delta.x, body->half_m.x) ||
            !camera_slab(interval, local.y, ray.delta.y, body->half_m.y) ||
            !camera_slab(interval, local.z, ray.delta.z, body->half_m.z))
            return 1;
        return interval[0];
    }
    float radius = body->radius_m + CAMERA_CLEARANCE_M;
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
