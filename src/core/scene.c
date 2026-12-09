/* scene.c: owns the bounded node graph and parent-before-child world matrices. */

#include <assert.h>
#include <math.h>
#include <stddef.h>

#include "nn3d/id.h"
#include "nn3d/scene.h"

/* Propagates any non-OK status. Permitted only in functions that acquire nothing. */
#define SCENE_TRY(expr)                       \
    do {                                      \
        scene_status_t scene_try_s_ = (expr); \
        if (scene_try_s_ != SCENE_OK)         \
            return scene_try_s_;              \
    } while (0)

/* Finds the first unused slot at or above first, including the append position. */
static size_t scene_find_free_slot(const scene_t *scene, size_t first);

/* Excludes trailing vacancies from the iteration range. */
static void scene_trim_slots(scene_t *scene);

/* True when parent may be linked under node. */
static bool scene_parent_ok(const scene_t *scene, size_t node, size_t parent);

/* Rejects a NULL scene or an out-of-range node. */
static scene_status_t scene_validate(const scene_t *scene, size_t node);

/* Rejects a NULL output pointer. Fails with SCENE_ERR_ARG. */
static scene_status_t scene_validate_out(const void *out);

/* Zeroes a new node and records its parent. */
static void scene_clear_node(scene_node_t *node, size_t parent);

/* Rebuilds one node's local matrix, then its world matrix. */
static void scene_compose(scene_t *scene, size_t idx);

/* Writes the local translation. */
static void scene_write_position(scene_t *scene, size_t node, vec3_t position);

/* Writes the local euler. */
static void scene_write_euler(scene_t *scene, size_t node, vec3_t euler_rad);

/* Writes the local scale. */
static void scene_write_scale(scene_t *scene, size_t node, vec3_t scale);

static bool scene_parent_ok(const scene_t *scene, size_t node, size_t parent)
{
    assert(scene != NULL);
    if (nn_is_none(parent))
        return true;
    if (parent >= scene->count || !scene->nodes[parent].occupied)
        return false;
    if (parent >= node)
        return false;
    return true;
}

static scene_status_t scene_validate(const scene_t *scene, size_t node)
{
    if (scene == NULL)
        return SCENE_ERR_ARG;
    if (node >= scene->count || !scene->nodes[node].occupied)
        return SCENE_ERR_BOUNDS;
    return SCENE_OK;
}

static scene_status_t scene_validate_out(const void *out)
{
    if (out == NULL)
        return SCENE_ERR_ARG;
    return SCENE_OK;
}

static void scene_clear_node(scene_node_t *node, size_t parent)
{
    assert(node != NULL);
    node->occupied = true;
    node->parent = parent;
    node->pose = SCENE_POSE_TRS;
    node->position = vec_zero();
    node->rotation = quat_identity();
    node->scale = vec_make(1.0f, 1.0f, 1.0f);
    node->local = mat_identity();
    node->world = mat_identity();
    node->mesh = mesh_empty();
    node->texture = (texture_t){ .id = 0, .width_px = 0, .height_px = 0 };
    node->material = (scene_material_t){ .tint = vec_make(1, 1, 1) };
    node->visible = false;
}

static void scene_compose(scene_t *scene, size_t idx)
{
    scene_node_t *node = NULL;

    assert(scene != NULL);
    assert(idx < scene->count);
    node = &scene->nodes[idx];
    if (node->pose == SCENE_POSE_TRS) {
        mat4_t linear = mat_mul(quat_matrix(node->rotation), mat_scale(node->scale));
        node->local = mat_mul(mat_translate(node->position), linear);
    }
    if (nn_is_none(node->parent)) {
        node->world = node->local;
        return;
    }
    assert(node->parent < idx);
    node->world = mat_mul(scene->nodes[node->parent].world, node->local);
}

static void scene_write_position(scene_t *scene, size_t node, vec3_t position)
{
    assert(node < scene->count);
    scene->nodes[node].position = position;
}

static void scene_write_euler(scene_t *scene, size_t node, vec3_t euler_rad)
{
    assert(node < scene->count);
    scene->nodes[node].rotation = quat_from_euler(euler_rad);
}

static void scene_write_scale(scene_t *scene, size_t node, vec3_t scale)
{
    assert(node < scene->count);
    scene->nodes[node].scale = scale;
}

scene_status_t scene_init(scene_t *scene)
{
    if (scene == NULL)
        return SCENE_ERR_ARG;
    scene->count = 0;
    return SCENE_OK;
}

scene_status_t scene_add(scene_t *scene, size_t *out_node, size_t parent)
{
    if (scene == NULL)
        return SCENE_ERR_ARG;
    if (out_node == NULL)
        return SCENE_ERR_ARG;
    if (!scene_parent_ok(scene, scene->count, parent))
        return SCENE_ERR_PARENT;

    size_t first = nn_is_none(parent) ? 0 : parent + 1;
    size_t slot = scene_find_free_slot(scene, first);
    if (slot == SCENE_MAX_NODES)
        return SCENE_ERR_FULL;
    scene_clear_node(&scene->nodes[slot], parent);
    *out_node = slot;
    if (slot == scene->count)
        scene->count++;
    return SCENE_OK;
}

scene_status_t scene_remove(scene_t *scene, size_t node)
{
    SCENE_TRY(scene_validate(scene, node));
    for (size_t child = node + 1; child < scene->count; child++) {
        if (scene->nodes[child].occupied && scene->nodes[child].parent == node)
            return SCENE_ERR_CHILDREN;
    }
    scene->nodes[node].occupied = false;
    scene_trim_slots(scene);
    return SCENE_OK;
}

scene_status_t scene_set_position(scene_t *scene, size_t node, vec3_t position)
{
    SCENE_TRY(scene_validate(scene, node));
    scene_write_position(scene, node, position);
    return SCENE_OK;
}

scene_status_t scene_set_euler(scene_t *scene, size_t node, vec3_t euler_rad)
{
    SCENE_TRY(scene_validate(scene, node));
    scene_write_euler(scene, node, euler_rad);
    return SCENE_OK;
}

scene_status_t scene_set_rotation(scene_t *scene, size_t node, quat_t rotation)
{
    SCENE_TRY(scene_validate(scene, node));
    quat_status_t status = quat_normalize(&rotation, rotation);
    if (status != QUAT_OK)
        return SCENE_ERR_ARG;
    scene->nodes[node].rotation = rotation;
    return SCENE_OK;
}

scene_status_t scene_set_scale(scene_t *scene, size_t node, vec3_t scale)
{
    SCENE_TRY(scene_validate(scene, node));
    scene_write_scale(scene, node, scale);
    return SCENE_OK;
}

scene_status_t scene_set_pose(scene_t *scene, size_t node, scene_pose_t pose)
{
    SCENE_TRY(scene_validate(scene, node));
    assert(pose == SCENE_POSE_TRS || pose == SCENE_POSE_MANUAL);
    scene->nodes[node].pose = pose;
    return SCENE_OK;
}

scene_status_t scene_set_local(scene_t *scene, size_t node, mat4_t local)
{
    SCENE_TRY(scene_validate(scene, node));
    scene->nodes[node].local = local;
    scene->nodes[node].pose = SCENE_POSE_MANUAL;
    return SCENE_OK;
}

scene_status_t scene_set_parent(scene_t *scene, size_t node, size_t parent)
{
    SCENE_TRY(scene_validate(scene, node));
    if (!scene_parent_ok(scene, node, parent))
        return SCENE_ERR_PARENT;
    scene->nodes[node].parent = parent;
    return SCENE_OK;
}

scene_status_t scene_set_drawable(scene_t *scene, size_t node, mesh_t mesh, texture_t texture)
{
    SCENE_TRY(scene_validate(scene, node));
    scene->nodes[node].mesh = mesh;
    scene->nodes[node].texture = texture;
    scene->nodes[node].visible = true;
    return SCENE_OK;
}

scene_status_t scene_set_material(scene_t *scene, size_t node, scene_material_t material)
{
    SCENE_TRY(scene_validate(scene, node));
    if (!isfinite(material.fog_per_m) || material.fog_per_m < 0)
        return SCENE_ERR_ARG;
    scene->nodes[node].material = material;
    return SCENE_OK;
}

scene_status_t scene_set_visible(scene_t *scene, size_t node, bool visible)
{
    SCENE_TRY(scene_validate(scene, node));
    scene->nodes[node].visible = visible;
    return SCENE_OK;
}

void scene_update(scene_t *scene)
{
    size_t idx = 0;

    assert(scene != NULL);
    assert(scene->count <= (size_t)SCENE_MAX_NODES);
    for (idx = 0; idx < scene->count; idx++) {
        if (scene->nodes[idx].occupied)
            scene_compose(scene, idx);
    }
}

scene_status_t scene_position(const scene_t *scene, vec3_t *out_position, size_t node)
{
    SCENE_TRY(scene_validate(scene, node));
    SCENE_TRY(scene_validate_out(out_position));
    *out_position = scene->nodes[node].position;
    return SCENE_OK;
}

scene_status_t scene_euler(const scene_t *scene, vec3_t *out_euler, size_t node)
{
    SCENE_TRY(scene_validate(scene, node));
    SCENE_TRY(scene_validate_out(out_euler));
    *out_euler = quat_euler(scene->nodes[node].rotation);
    return SCENE_OK;
}

scene_status_t scene_world_position(const scene_t *scene, vec3_t *out_position, size_t node)
{
    SCENE_TRY(scene_validate(scene, node));
    SCENE_TRY(scene_validate_out(out_position));
    *out_position = mat_translation(scene->nodes[node].world);
    return SCENE_OK;
}

scene_status_t scene_planar_forward(const scene_t *scene, vec3_t *out_forward, size_t node)
{
    vec3_t forward = vec_zero();

    SCENE_TRY(scene_validate(scene, node));
    SCENE_TRY(scene_validate_out(out_forward));
    forward = mat_forward(scene->nodes[node].world);
    forward.y = 0.0f;
    *out_forward = vec_normalize(forward);
    return SCENE_OK;
}

scene_status_t scene_world(const scene_t *scene, mat4_t *out_world, size_t node)
{
    SCENE_TRY(scene_validate(scene, node));
    SCENE_TRY(scene_validate_out(out_world));
    *out_world = scene->nodes[node].world;
    return SCENE_OK;
}

static size_t scene_find_free_slot(const scene_t *scene, size_t first)
{
    assert(scene != NULL && first <= scene->count);
    size_t slot = first;
    while (slot < scene->count && scene->nodes[slot].occupied)
        slot++;
    return slot;
}

static void scene_trim_slots(scene_t *scene)
{
    assert(scene != NULL && scene->count <= SCENE_MAX_NODES);
    while (scene->count > 0 && !scene->nodes[scene->count - 1].occupied)
        scene->count--;
}
