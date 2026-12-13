/* Flatten the selected glTF tree once, then stage each instance before publishing it. */

#include <assert.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gltf_import.h"
#include "../gltf_gpu_internal.h"

typedef struct {
    const cgltf_node *source;
    size_t parent;
} gltf_visit_t;

typedef struct {
    scene_t scene;
    size_t slots[SCENE_MAX_NODES];
    nn_ref_t skin_nodes[SCENE_MAX_NODES];
    const gltf_asset_t *asset;
    gltf_placement_t placement;
} gltf_stage_t;

/* Seeds the queue with the selected scene's roots, or every root for a scene-less file. */
static gltf_status_t gltf_queue_roots(gltf_visit_t *queue, size_t *out_count,
                                      const cgltf_data *data);

/* Traverses a validated forest in breadth-first order. */
static gltf_status_t gltf_walk(gltf_asset_t *asset, gltf_visit_t *queue, const cgltf_data *data,
                               const size_t *first);

/* Records one transform with its span of mesh primitives. */
static gltf_status_t gltf_read_transform(gltf_node_t *out, gltf_visit_t visit,
                                         const cgltf_data *data, const size_t *first);

/* Retains editable TRS channels for nodes without an authored matrix. */
static gltf_status_t gltf_read_pose(gltf_node_t *out, const cgltf_node *node);

/* Copies a finite column-major transform without decomposition. */
static gltf_status_t gltf_read_matrix(gltf_node_t *out, const cgltf_node *node);

/* Inserts each transform after its parent. Slots stay live throughout this append-only pass. */
static gltf_status_t gltf_populate(gltf_stage_t *stage);

/* Allocates one slot, translating capacity errors separately. */
static gltf_status_t gltf_add_slot(scene_t *scene, size_t *out, size_t parent);

/* Sets the local pose without decomposing or transposing a supplied matrix. */
static gltf_status_t gltf_set_pose(scene_t *scene, size_t slot, const gltf_node_t *node);

/* Places the first primitive on the node itself, then adds identity children for the rest. */
static gltf_status_t gltf_attach_surfaces(gltf_stage_t *stage, const gltf_node_t *node,
                                          size_t slot);

/* Binds one material, borrowing handles only for an uploaded instance. */
static gltf_status_t gltf_attach_surface(gltf_stage_t *stage, size_t slot, size_t mesh);

gltf_status_t gltf_scene_add(scene_t *scene, size_t *out_needed, const gltf_asset_t *asset,
                             gltf_placement_t placement)
{
    if (!scene || !out_needed || !asset)
        return GLTF_ERR_ARG;
    if (placement.gpu && placement.gpu->asset != asset)
        return GLTF_ERR_ARG;
    *out_needed = asset->info.slots;
    if (placement.skin_nodes && !asset->skeleton.count)
        return GLTF_ERR_ARG;
    if (placement.skin_nodes && placement.skin_capacity < asset->info.meshes)
        return GLTF_ERR_CAPACITY;
    if (*out_needed > SCENE_MAX_NODES)
        return GLTF_ERR_CAPACITY;
    gltf_stage_t *stage = malloc(sizeof(*stage));
    if (!stage)
        return GLTF_ERR_ALLOC;
    memcpy(&stage->scene, scene, sizeof(*scene));
    stage->asset = asset;
    stage->placement = placement;
    gltf_status_t status = gltf_populate(stage);
    if (status == GLTF_OK) {
        memcpy(scene, &stage->scene, sizeof(*scene));
        if (placement.skin_nodes)
            memcpy(placement.skin_nodes, stage->skin_nodes,
                   asset->info.meshes * sizeof(*stage->skin_nodes));
    }
    free(stage);
    return status;
}

gltf_status_t gltf_read_nodes(gltf_asset_t *asset, const cgltf_data *data)
{
    assert(asset && data);
    if (!data->nodes_count)
        return GLTF_ERR_FORMAT;
    asset->nodes = calloc(data->nodes_count, sizeof(*asset->nodes));
    if (!asset->nodes)
        return GLTF_ERR_ALLOC;
    gltf_visit_t *queue = calloc(data->nodes_count, sizeof(*queue));
    if (!queue)
        return GLTF_ERR_ALLOC;
    size_t *first = calloc(data->meshes_count + 1, sizeof(*first));
    if (!first) {
        free(queue);
        return GLTF_ERR_ALLOC;
    }
    for (size_t i = 0; i < data->meshes_count; i++)
        first[i + 1] = first[i] + data->meshes[i].primitives_count;
    gltf_status_t status = gltf_walk(asset, queue, data, first);
    free(first);
    free(queue);
    return status;
}

static gltf_status_t gltf_queue_roots(gltf_visit_t *queue, size_t *out_count,
                                      const cgltf_data *data)
{
    assert(queue && out_count && data);
    const cgltf_scene *scene = data->scene;
    if (!scene && data->scenes_count)
        scene = &data->scenes[0];
    size_t count = 0;
    size_t candidates = scene ? scene->nodes_count : data->nodes_count;
    for (size_t i = 0; i < candidates; i++) {
        const cgltf_node *node = scene ? scene->nodes[i] : &data->nodes[i];
        if (node->parent)
            continue;
        if (count >= data->nodes_count)
            return GLTF_ERR_FORMAT;
        queue[count] = (gltf_visit_t){ .source = node, .parent = NN_NONE };
        count++;
    }
    *out_count = count;
    return count ? GLTF_OK : GLTF_ERR_FORMAT;
}

static gltf_status_t gltf_walk(gltf_asset_t *asset, gltf_visit_t *queue, const cgltf_data *data,
                               const size_t *first)
{
    assert(asset && queue && data && first);
    size_t count = 0;
    GLTF_TRY(gltf_queue_roots(queue, &count, data));
    for (size_t i = 0; i < count; i++) {
        gltf_node_t *node = &asset->nodes[i];
        GLTF_TRY(gltf_read_transform(node, queue[i], data, first));
        asset->info.slots += node->mesh_count ? node->mesh_count : 1;
        const cgltf_node *source = queue[i].source;
        if (source->children_count > data->nodes_count - count)
            return GLTF_ERR_FORMAT;
        for (size_t j = 0; j < source->children_count; j++)
            queue[count + j] = (gltf_visit_t){ .source = source->children[j], .parent = i };
        count += source->children_count;
    }
    asset->info.nodes = count;
    return GLTF_OK;
}

static gltf_status_t gltf_read_transform(gltf_node_t *out, gltf_visit_t visit,
                                         const cgltf_data *data, const size_t *first)
{
    assert(out && visit.source && data && first);
    const cgltf_node *node = visit.source;
    if (node->has_mesh_gpu_instancing)
        return GLTF_ERR_UNSUPPORTED;
    if (node->has_matrix && (node->has_translation || node->has_rotation || node->has_scale))
        return GLTF_ERR_FORMAT;
    out->source_index = cgltf_node_index(data, node);
    out->parent = visit.parent;
    if (node->mesh) {
        out->first_mesh = first[cgltf_mesh_index(data, node->mesh)];
        out->mesh_count = node->mesh->primitives_count;
    }
    return gltf_read_pose(out, node);
}

static gltf_status_t gltf_read_pose(gltf_node_t *out, const cgltf_node *node)
{
    assert(out && node);
    if (node->has_matrix)
        return gltf_read_matrix(out, node);
    out->pose = SCENE_POSE_TRS;
    const float *p = node->translation;
    const float *s = node->scale;
    const float *q = node->rotation;
    for (size_t i = 0; i < GLTF_XYZ; i++) {
        if (!isfinite(p[i]) || !isfinite(s[i]))
            return GLTF_ERR_FORMAT;
    }
    out->position = vec_make(p[0], p[1], p[GLTF_Z]);
    out->scale = vec_make(s[0], s[1], s[GLTF_Z]);
    quat_t rotation = { .imaginary = {q[0], q[1], q[GLTF_Z]}, .w = q[GLTF_W] };
    quat_status_t status = quat_normalize(&out->rotation, rotation);
    if (status != QUAT_OK)
        return GLTF_ERR_FORMAT;
    return GLTF_OK;
}

static gltf_status_t gltf_read_matrix(gltf_node_t *out, const cgltf_node *node)
{
    assert(out && node && node->has_matrix);
    for (size_t i = 0; i < MAT_FLOATS; i++) {
        if (!isfinite(node->matrix[i]))
            return GLTF_ERR_FORMAT;
    }
    out->pose = SCENE_POSE_MANUAL;
    memcpy(out->matrix.m, node->matrix, sizeof(out->matrix.m));
    return GLTF_OK;
}

static gltf_status_t gltf_populate(gltf_stage_t *stage)
{
    assert(stage && stage->asset);
    for (size_t i = 0; i < stage->asset->info.nodes; i++) {
        const gltf_node_t *node = &stage->asset->nodes[i];
        size_t parent = nn_is_none(node->parent) ? stage->placement.parent :
                        stage->slots[node->parent];
        GLTF_TRY(gltf_add_slot(&stage->scene, &stage->slots[i], parent));
        GLTF_TRY(gltf_set_pose(&stage->scene, stage->slots[i], node));
        GLTF_TRY(gltf_attach_surfaces(stage, node, stage->slots[i]));
    }
    return GLTF_OK;
}

static gltf_status_t gltf_add_slot(scene_t *scene, size_t *out, size_t parent)
{
    assert(scene && out);
    scene_status_t status = scene_add(scene, out, parent);
    if (status == SCENE_ERR_FULL)
        return GLTF_ERR_CAPACITY;
    return status == SCENE_OK ? GLTF_OK : GLTF_ERR_SCENE;
}

static gltf_status_t gltf_set_pose(scene_t *scene, size_t slot, const gltf_node_t *node)
{
    assert(scene && node && slot < scene->count);
    if (node->pose == SCENE_POSE_MANUAL) {
        scene_status_t status = scene_set_local(scene, slot, node->matrix);
        return status == SCENE_OK ? GLTF_OK : GLTF_ERR_SCENE;
    }
    scene_status_t status = scene_set_position(scene, slot, node->position);
    if (status != SCENE_OK)
        return GLTF_ERR_SCENE;
    status = scene_set_rotation(scene, slot, node->rotation);
    if (status != SCENE_OK)
        return GLTF_ERR_SCENE;
    status = scene_set_scale(scene, slot, node->scale);
    return status == SCENE_OK ? GLTF_OK : GLTF_ERR_SCENE;
}

static gltf_status_t gltf_attach_surfaces(gltf_stage_t *stage, const gltf_node_t *node,
                                          size_t slot)
{
    assert(stage && node);
    for (size_t i = 0; i < node->mesh_count; i++) {
        size_t surface = slot;
        if (i)
            GLTF_TRY(gltf_add_slot(&stage->scene, &surface, slot));
        GLTF_TRY(gltf_attach_surface(stage, surface, node->first_mesh + i));
    }
    return GLTF_OK;
}

static gltf_status_t gltf_attach_surface(gltf_stage_t *stage, size_t slot, size_t mesh)
{
    assert(stage && mesh < stage->asset->info.meshes);
    const gltf_mesh_t *part = &stage->asset->meshes[mesh];
    if (stage->placement.skin_nodes &&
        scene_capture_ref(&stage->scene, &stage->skin_nodes[mesh], slot) != SCENE_OK)
        return GLTF_ERR_SCENE;
    const gltf_gpu_t *gpu = stage->placement.gpu;
    scene_material_t material = part->material;
    texture_t texture = gpu ? gpu->white : (texture_t){0};
    texture_t *targets[GLTF_MAP_COUNT] = {
        [GLTF_MAP_BASE_COLOR] = &texture,
        [GLTF_MAP_METALLIC_ROUGHNESS] = &material.metallic_roughness,
        [GLTF_MAP_NORMAL] = &material.normal_map,
        [GLTF_MAP_EMISSIVE] = &material.emissive_map
    };
    for (size_t i = 0; gpu && i < GLTF_MAP_COUNT; i++) {
        gltf_map_t map = part->maps[i];
        if (!nn_is_none(map.image))
            *targets[i] = gpu->images[map.image].by_space[map.space];
    }
    scene_status_t status = scene_set_material(&stage->scene, slot, material);
    if (status != SCENE_OK)
        return GLTF_ERR_SCENE;
    if (!gpu)
        return GLTF_OK;
    status = scene_set_drawable(&stage->scene, slot, gpu->meshes[mesh], texture);
    return status == SCENE_OK ? GLTF_OK : GLTF_ERR_SCENE;
}
