/* draw_queue.c: one fixed-capacity view and caster list, ordered without device calls. */

#include <assert.h>
#include <math.h>
#include <string.h>

#include "nn3d/animation.h"
#include "nn3d/draw_queue.h"
#include "scene_internal.h"

enum { DRAW_LAYER_BIT = 63, DRAW_NAME_BITS = 32, DRAW_FOCAL_Y = MAT_ORDER + 1 };
enum { DRAW_SLOTS = 2 * SCENE_MAX_NODES };
static const uint64_t DRAW_BLEND = UINT64_C(1) << DRAW_LAYER_BIT;
/* Multiplication by the fractional golden ratio spreads sequential and strided names. */
static const uint32_t DRAW_HASH = UINT32_C(2654435769);
static const float DRAW_HALF = 0.5f;
static const float DRAW_BAND = 0.05f;

typedef struct {
    mat4_t clip;
    draw_view_t view;
    float focal_px;
    const scene_node_t *nodes;
    uint32_t owners[DRAW_SLOTS];
} draw_frame_t;

/* All levels share this conservative sphere in view space. */
typedef struct {
    vec3_t centre;
    float radius_m;
    float focal_px;
} draw_bounds_t;

/* Index the borrowed palettes in the required queue. Reject mismatched or stale references. */
static draw_status_t draw_index_skins(draw_queue_t *queue, const scene_t *scene,
                                      const draw_view_t *view);

/* Check each level of a live node against a required palette before indexing it. */
static bool draw_is_skin_valid(const scene_node_t *node, const draw_skin_t *skin);

/* Append at most one draw to the required list. Reject a malformed borrowed descriptor. */
static draw_status_t draw_gather(draw_queue_t *queue, const scene_node_t *node, size_t index,
                                 draw_frame_t *frame);

/* Number opaque textures on first use. A layer with equal depth then depends on the
 * scene instead of the driver's texture allocation order. */
static uint32_t draw_texture_order(draw_frame_t *frame, size_t index);

/* Bound all meshes of the live node in the current pose. A NULL palette means bind pose. */
static float draw_radius(const scene_node_t *node, const draw_skin_t *skin);

/* Select a shared colour/shadow mesh in live storage. False means culled. */
static bool draw_select_mesh(draw_history_t *history, mesh_t *mesh, const scene_node_t *node,
                             draw_bounds_t bounds);

/* Test a finite positive cutoff in view space without taking a square root. */
static bool draw_is_distant(vec3_t centre, float limit_m);

/* Bound the largest scale exactly for perpendicular transformed axes. */
static float draw_scale(mat4_t world);

/* Refresh history by value. Return the prior level only for the same node and preset. */
static size_t draw_previous_level(draw_history_t *history, const scene_node_t *node);

/* Insert one entry stably into required storage with at least one spare slot. */
static void draw_insert(draw_queue_t *queue, draw_entry_t entry);

/* Locate the first greater key in the required list. Equal keys retain scene order. */
static size_t draw_upper_bound(const draw_queue_t *queue, draw_key_t key);

/* Order opaque state first, transparent depth first. */
static bool draw_is_before(draw_key_t a, draw_key_t b);

float draw_radius_px(vec3_t centre, float radius_m, float focal_px)
{
    double z = -(double)centre.z;
    if (z <= radius_m)
        return INFINITY;
    double span = (z - radius_m) * (z + radius_m);
    double radial = (double)centre.x * centre.x + (double)centre.y * centre.y;
    return (float)((double)radius_m * focal_px * sqrt(span + radial) / span);
}

size_t draw_level(const scene_detail_t *detail, size_t previous, float radius_px)
{
    if (!scene_has_valid_lod_range(detail))
        return 0;
    bool known = previous >= detail->finest && previous <= detail->count;
    float band = known ? DRAW_BAND : 0;
    size_t level = known ? previous : detail->finest;
    while (level < detail->count && radius_px < detail->levels[level].below_px * (1 - band)) {
        ++level;
    }
    while (level > detail->finest && radius_px > detail->levels[level - 1].below_px * (1 + band)) {
        --level;
    }
    return level;
}

draw_status_t draw_collect(draw_queue_t *queue, const scene_t *scene, draw_view_t view)
{
    if (!queue)
        return DRAW_ERR_ARG;
    queue->count = 0;
    if (!scene || scene->count > SCENE_MAX_NODES || view.height_px <= 0)
        return DRAW_ERR_ARG;
    float focal = view.projection.m[DRAW_FOCAL_Y] * (float)view.height_px * DRAW_HALF;
    if (!isfinite(focal) || focal <= 0)
        return DRAW_ERR_ARG;
    if (view.padding_m) {
        for (size_t i = 0; i < scene->count; ++i) {
            if (!isfinite(view.padding_m[i]) || view.padding_m[i] < 0)
                return DRAW_ERR_ARG;
        }
    }
    draw_status_t indexed = draw_index_skins(queue, scene, &view);
    if (indexed != DRAW_OK)
        return indexed;
    draw_frame_t frame = {
        .nodes = scene->nodes,
        .clip = mat_mul(view.projection, view.view), .view = view, .focal_px = focal
    };
    for (size_t i = 0; i < scene->count; ++i) {
        size_t before = queue->count;
        draw_status_t status = draw_gather(queue, &scene->nodes[i], i, &frame);
        if (status != DRAW_OK) {
            queue->count = 0;
            return status;
        }
        /* Off-camera casters still submit a mesh and keep their level. */
        if (queue->count == before)
            queue->history[i].generation = 0;
    }
    assert(queue->count <= scene->count);
    return DRAW_OK;
}

static draw_status_t draw_index_skins(draw_queue_t *queue, const scene_t *scene,
                                      const draw_view_t *view)
{
    assert(queue && scene && view);
    assert(scene->count <= SCENE_MAX_NODES);
    memset(queue->skin_by_slot, 0, sizeof(queue->skin_by_slot));
    if (view->skin_count > scene->count || (view->skin_count && !view->skins))
        return DRAW_ERR_ARG;
    for (size_t i = 0; i < view->skin_count; ++i) {
        const draw_skin_t *skin = &view->skins[i];
        size_t slot = NN_NONE;
        scene_status_t status = scene_resolve_ref(scene, &slot, skin->node);
        if (status != SCENE_OK || queue->skin_by_slot[slot])
            return DRAW_ERR_ARG;
        if (!draw_is_skin_valid(&scene->nodes[slot], skin))
            return DRAW_ERR_ARG;
        queue->skin_by_slot[slot] = i + 1;
    }
    return DRAW_OK;
}

static bool draw_is_skin_valid(const scene_node_t *node, const draw_skin_t *skin)
{
    assert(node && skin);
    if (!skin->matrices || !skin->count || !node->mesh.skin_vbo ||
        node->mesh.joint_count != skin->count)
        return false;
    const scene_detail_t *detail = node->detail;
    if (!detail)
        return true;
    if (!scene_has_valid_lod_range(detail))
        return false;
    for (size_t i = 0; i < detail->count; ++i) {
        mesh_t mesh = detail->levels[i].mesh;
        if (!mesh.skin_vbo || mesh.joint_count != skin->count)
            return false;
    }
    return true;
}

static draw_status_t draw_gather(draw_queue_t *queue, const scene_node_t *node, size_t index,
                                 draw_frame_t *frame)
{
    assert(queue && node && frame);
    assert(index < SCENE_MAX_NODES);
    if (!node->occupied || !node->visible || !mesh_is_live(node->mesh) || !node->texture.id)
        return DRAW_OK;
    bool blend = node->material.blend == SCENE_BLENDED;
    if (blend && node->material.opacity == 0)
        return DRAW_OK;
    if (node->detail && !scene_has_valid_lod_range(node->detail))
        return DRAW_ERR_ARG;
    size_t palette = queue->skin_by_slot[index];
    const draw_skin_t *skin = palette ? &frame->view.skins[palette - 1] : NULL;
    float radius = draw_radius(node, skin);
    if (frame->view.padding_m) {
        radius += frame->view.padding_m[index];
        if (!isfinite(radius))
            return DRAW_ERR_ARG;
    }
    bool caster = frame->view.shadows && !blend && !node->material.no_shadow;
    bool visible = mat_is_sphere_visible(mat_mul(frame->clip, node->world), radius);
    if (!visible && !caster)
        return DRAW_OK;
    draw_bounds_t bounds = {
        .centre = mat_mul_point(frame->view.view, mat_translation(node->world)),
        .radius_m = radius, .focal_px = frame->focal_px
    };
    mesh_t mesh = node->mesh;
    bool keep = draw_select_mesh(&queue->history[index], &mesh, node, bounds);
    if (!keep)
        return DRAW_OK;
    draw_key_t key = {
        .layer_program = (blend ? DRAW_BLEND : 0) | frame->view.program,
        .texture_mesh = ((uint64_t)node->texture.id << DRAW_NAME_BITS) | mesh.vao,
        .depth_m = -bounds.centre.z
    };
    if (!blend)
        key.texture_order = draw_texture_order(frame, index);
    draw_entry_t entry = {.key = key, .node = index, .mesh = mesh, .radius_m = radius,
                          .visible = visible, .caster = caster};
    draw_insert(queue, entry);
    return DRAW_OK;
}

static uint32_t draw_texture_order(draw_frame_t *frame, size_t index)
{
    assert(frame && index < SCENE_MAX_NODES);
    const scene_node_t *nodes = frame->nodes;
    uint32_t id = nodes[index].texture.id;
    uint32_t mixed = id * DRAW_HASH;
    size_t slot = (size_t)(((uint64_t)mixed * DRAW_SLOTS) >> DRAW_NAME_BITS);
    /* At most one entry per node. At least half the slots remain empty. */
    for (size_t i = 0; i < DRAW_SLOTS && frame->owners[slot]; ++i) {
        uint32_t first = frame->owners[slot] - 1u;
        if (nodes[first].texture.id == id)
            return first;
        slot = (slot + 1) % DRAW_SLOTS;
    }
    assert(!frame->owners[slot]);
    frame->owners[slot] = (uint32_t)(index + 1);
    return (uint32_t)index;
}

static float draw_radius(const scene_node_t *node, const draw_skin_t *skin)
{
    assert(node != NULL);
    const scene_detail_t *detail = node->detail;
    float radius = node->mesh.radius_m;
    size_t levels = detail ? detail->count : 0;
    assert(levels < SCENE_MAX_LODS);
    for (size_t i = 0; i < levels; ++i) {
        radius = fmaxf(radius, detail->levels[i].mesh.radius_m);
    }
    if (skin)
        radius = anim_compute_radius(radius, skin->matrices, skin->count);
    return radius;
}

static bool draw_select_mesh(draw_history_t *history, mesh_t *mesh, const scene_node_t *node,
                             draw_bounds_t bounds)
{
    assert(history && mesh);
    assert(node != NULL);
    const scene_detail_t *detail = node->detail;
    if (detail && detail->max_distance_m > 0 &&
        draw_is_distant(bounds.centre, detail->max_distance_m))
        return false;
    if (!detail || (detail->count == 0 && detail->min_radius_px == 0)) {
        history->generation = 0;
        return true;
    }
    float radius = bounds.radius_m * draw_scale(node->world);
    float pixels = draw_radius_px(bounds.centre, radius, bounds.focal_px);
    if (pixels < detail->min_radius_px)
        return false;
    size_t previous = draw_previous_level(history, node);
    size_t level = draw_level(detail, previous, pixels);
    history->level = level;
    if (level) {
        *mesh = detail->levels[level - 1].mesh;
    }
    return true;
}

static bool draw_is_distant(vec3_t centre, float limit_m)
{
    assert(limit_m > 0);
    double x = centre.x;
    double y = centre.y;
    double z = centre.z;
    return x * x + y * y + z * z > (double)limit_m * limit_m;
}

static float draw_scale(mat4_t world)
{
    /* Row sums of the Gram matrix bound shear from scaled ancestors. */
    vec3_t x = mat_right(world);
    vec3_t y = mat_up_axis(world);
    vec3_t z = mat_forward(world);
    float xy = fabsf(vec_dot(x, y));
    float xz = fabsf(vec_dot(x, z));
    float yz = fabsf(vec_dot(y, z));
    float bound = fmaxf(vec_dot(x, x) + xy + xz, vec_dot(y, y) + xy + yz);
    return sqrtf(fmaxf(bound, vec_dot(z, z) + xz + yz));
}

static size_t draw_previous_level(draw_history_t *history, const scene_node_t *node)
{
    assert(history && node);
    const scene_detail_t *detail = node->detail;
    assert(detail && detail->count < SCENE_MAX_LODS);
    bool known = history->generation == node->generation && history->base_vao == node->mesh.vao &&
                 history->finest == detail->finest;
    for (size_t i = 0; i < SCENE_MAX_LODS - 1; ++i) {
        float threshold = i < detail->count ? detail->levels[i].below_px : 0;
        if (threshold != history->below_px[i]) {
            known = false;
        }
        history->below_px[i] = threshold;
    }
    history->generation = node->generation;
    history->base_vao = node->mesh.vao;
    history->finest = detail->finest;
    return known ? history->level : SCENE_MAX_LODS;
}

static void draw_insert(draw_queue_t *queue, draw_entry_t entry)
{
    assert(queue && queue->count < SCENE_MAX_NODES);
    size_t at = draw_upper_bound(queue, entry.key);
    draw_entry_t *slot = &queue->entries[at];
    assert(at <= queue->count);
    if (at < queue->count) {
        memmove(slot + 1, slot, (queue->count - at) * sizeof(*slot));
    }
    *slot = entry;
    queue->count++;
}

static size_t draw_upper_bound(const draw_queue_t *queue, draw_key_t key)
{
    assert(queue && queue->count < SCENE_MAX_NODES);
    size_t high = queue->count;
    if (high == 0 || !draw_is_before(key, queue->entries[high - 1].key))
        return high;
    size_t low = 0;
    high--;
    while (low < high) {
        size_t middle = low + ((high - low) >> 1);
        if (draw_is_before(key, queue->entries[middle].key)) {
            high = middle;
        } else {
            low = middle + 1;
        }
    }
    return low;
}

static bool draw_is_before(draw_key_t a, draw_key_t b)
{
    bool blend = (a.layer_program & DRAW_BLEND) != 0;
    if (blend != ((b.layer_program & DRAW_BLEND) != 0))
        return !blend;
    /* Stable insertion keeps equal-depth blends in scene order, regardless of GL names. */
    if (blend)
        return a.depth_m > b.depth_m;
    if (a.layer_program != b.layer_program)
        return a.layer_program < b.layer_program;
    if (a.texture_order != b.texture_order)
        return a.texture_order < b.texture_order;
    if (a.texture_mesh != b.texture_mesh)
        return a.texture_mesh < b.texture_mesh;
    return a.depth_m < b.depth_m;
}
