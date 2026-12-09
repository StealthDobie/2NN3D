/* camera.c: owns chase-boom and free-camera poses. Forward is local -Z. */

#include <math.h>

#include "camera.h"
#include "id.h"

static const float CAMERA_BOOM_MIN = 0.15f;
static const float CAMERA_BOOM_MAX = 1.15f;
static const float CAMERA_BOOM_PER_PX = 0.004f;
static const float CAMERA_DISTANCE_M = 6.5f;
static const float CAMERA_HEIGHT_M = 1.8f;
static const float CAMERA_LOOK_HEIGHT_M = 0.9f;
static const float CAMERA_FOV_Y_RAD = 1.0f;
static const float CAMERA_NEAR_M = 0.1f;
static const float CAMERA_FAR_M = 250.0f;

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
static camera_status_t camera_write_chase(camera_t *camera, scene_t *scene);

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

static camera_status_t camera_write_chase(camera_t *camera, scene_t *scene)
{
    vec3_t boom = camera_boom(camera->boom_rad, camera->distance_m, camera->height_m);
    vec3_t target = vec_make(0.0f, camera->look_height_m, 0.0f);
    mat4_t local = mat_identity();

    CAMERA_TRY(camera_from_mat(mat_camera_world(&local, boom, target, vec_up())));
    return camera_from_scene(scene_set_local(scene, camera->node, local));
}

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

camera_status_t camera_init(camera_t *camera)
{
    if (camera == NULL)
        return CAMERA_ERR_ARG;
    camera->node = NN_NONE;
    camera->follow = NN_NONE;
    camera->boom_rad = CAMERA_BOOM_MIN;
    camera->distance_m = CAMERA_DISTANCE_M;
    camera->height_m = CAMERA_HEIGHT_M;
    camera->look_height_m = CAMERA_LOOK_HEIGHT_M;
    camera->fov_y_rad = CAMERA_FOV_Y_RAD;
    camera->near_m = CAMERA_NEAR_M;
    camera->far_m = CAMERA_FAR_M;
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
    return camera_write_chase(camera, scene);
}

camera_status_t camera_detach(camera_t *camera, scene_t *scene)
{
    mat4_t world = mat_identity();
    vec3_t forward = vec_zero();
    vec3_t position = vec_zero();
    vec3_t euler = vec_zero();

    if (camera == NULL || scene == NULL)
        return CAMERA_ERR_ARG;
    if (nn_is_none(camera->node))
        return CAMERA_ERR_ARG;

    CAMERA_TRY(camera_from_scene(scene_world(scene, &world, camera->node)));
    forward = mat_forward(world);
    position = mat_translation(world);
    euler = camera_euler_from_forward(forward);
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
    camera->boom_rad = vec_clampf(camera->boom_rad + delta_px * CAMERA_BOOM_PER_PX,
                                  CAMERA_BOOM_MIN, CAMERA_BOOM_MAX);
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
    return camera_write_chase(camera, scene);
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
    mat_perspective_t frustum;

    if (camera == NULL || out_projection == NULL)
        return CAMERA_ERR_ARG;
    frustum.fov_y_rad = camera->fov_y_rad;
    frustum.aspect = aspect;
    frustum.near_m = camera->near_m;
    frustum.far_m = camera->far_m;
    return camera_from_mat(mat_perspective(out_projection, frustum));
}
