/* draw_queue.c: one fixed-capacity view and caster list, ordered without device calls. */

#include <math.h>

#include "nn3d/draw_queue.h"

enum { DRAW_LAYER_BIT = 63, DRAW_NAME_BITS = 32, DRAW_FOCAL_Y = MAT_ORDER + 1 };
static const uint64_t DRAW_BLEND = UINT64_C(1) << DRAW_LAYER_BIT;
static const float DRAW_HALF = 0.5f;
static const float DRAW_BAND = 0.05f;

/* Upper bound on the largest scale, exact for perpendicular transformed axes. */
static float draw_scale(mat4_t world);

/* Picks a shared mesh for colour and shadow, returning false for a culled sphere. */
static bool draw_detail(mesh_t *mesh, draw_history_t *history, const scene_node_t *node,
                        vec3_t centre, float radius, float focal);

/* Orders opaque state first and transparent depth first. */
static bool draw_before(draw_key_t a, draw_key_t b);

/* Inserts one entry stably, without a second copy of the list. */
static void draw_insert(draw_queue_t *queue, draw_entry_t entry);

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
    if (detail == NULL || detail->count >= SCENE_MAX_LODS)
        return 0;
    bool known = previous <= detail->count;
    float band = known ? DRAW_BAND : 0;
    size_t level = known ? previous : 0;
    while (level < detail->count && radius_px < detail->levels[level].below_px * (1 - band))
        level++;
    while (level > 0 && radius_px > detail->levels[level - 1].below_px * (1 + band))
        level--;
    return level;
}

bool draw_collect(draw_queue_t *queue, const scene_t *scene, draw_view_t view)
{
    if (queue == NULL || scene == NULL || scene->count > SCENE_MAX_NODES || view.height_px <= 0)
        return false;
    queue->count = 0;
    mat4_t clip = mat_mul(view.projection, view.view);
    float focal = view.projection.m[DRAW_FOCAL_Y] * (float)view.height_px * DRAW_HALF;
    for (size_t i = 0; i < scene->count; i++) {
        const scene_node_t *node = &scene->nodes[i];
        if (!node->occupied || !node->visible || !mesh_is_live(node->mesh) || !node->texture.id)
            continue;
        bool blend = node->material.blend == SCENE_BLENDED;
        if (blend && node->material.opacity == 0)
            continue;
        bool caster = view.shadows && !blend && !node->material.no_shadow;
        mesh_t mesh = node->mesh;
        float radius = mesh.radius_m;
        if (node->detail != NULL) {
            if (node->detail->count >= SCENE_MAX_LODS)
                return false;
            for (size_t j = 0; j < node->detail->count; j++)
                radius = fmaxf(radius, node->detail->levels[j].mesh.radius_m);
        }
        bool visible = mat_is_sphere_visible(mat_mul(clip, node->world), radius);
        if (!visible && !caster)
            continue;
        vec3_t centre = mat_mul_point(view.view, mat_translation(node->world));
        if (!draw_detail(&mesh, &queue->history[i], node, centre, radius, focal))
            continue;
        draw_key_t key = {
            .layer_program = (blend ? DRAW_BLEND : 0) | view.program,
            .texture_mesh = ((uint64_t)node->texture.id << DRAW_NAME_BITS) | mesh.vao,
            .depth_m = -centre.z
        };
        draw_insert(queue, (draw_entry_t){key, i, mesh, visible, caster});
    }
    return true;
}

static float draw_scale(mat4_t world)
{
    /* Bound the largest eigenvalue of the Gram matrix by its largest absolute row sum.
     * Unlike the longest column, this also covers nonuniform scale above a rotated child. */
    vec3_t x = mat_right(world), y = mat_up_axis(world), z = mat_forward(world);
    float xy = fabsf(vec_dot(x, y)), xz = fabsf(vec_dot(x, z)), yz = fabsf(vec_dot(y, z));
    float bound = fmaxf(vec_dot(x, x) + xy + xz, vec_dot(y, y) + xy + yz);
    return sqrtf(fmaxf(bound, vec_dot(z, z) + xz + yz));
}

static bool draw_detail(mesh_t *mesh, draw_history_t *history, const scene_node_t *node,
                        vec3_t centre, float radius, float focal)
{
    const scene_detail_t *detail = node->detail;
    if (detail == NULL) {
        history->generation = 0;
        return true;
    }
    if (detail->max_distance_m > 0 && vec_length(centre) > detail->max_distance_m)
        return false;
    float pixels = draw_radius_px(centre, radius * draw_scale(node->world), focal);
    if (pixels < detail->min_radius_px)
        return false;
    bool known = history->generation == node->generation && history->base_vao == mesh->vao;
    for (size_t i = 0; i < SCENE_MAX_LODS - 1; i++) {
        float threshold = i < detail->count ? detail->levels[i].below_px : 0;
        if (threshold != history->below_px[i])
            known = false;
        history->below_px[i] = threshold;
    }
    size_t level = draw_level(detail, known ? history->level : SCENE_MAX_LODS, pixels);
    history->generation = node->generation;
    history->base_vao = mesh->vao;
    history->level = level;
    if (level)
        *mesh = detail->levels[level - 1].mesh;
    return true;
}

static bool draw_before(draw_key_t a, draw_key_t b)
{
    bool blend = (a.layer_program & DRAW_BLEND) != 0;
    if (blend != ((b.layer_program & DRAW_BLEND) != 0))
        return !blend;
    if (blend && a.depth_m != b.depth_m)
        return a.depth_m > b.depth_m;
    if (a.layer_program != b.layer_program)
        return a.layer_program < b.layer_program;
    if (a.texture_mesh != b.texture_mesh)
        return a.texture_mesh < b.texture_mesh;
    return a.depth_m < b.depth_m;
}

static void draw_insert(draw_queue_t *queue, draw_entry_t entry)
{
    size_t at = queue->count;
    while (at > 0 && draw_before(entry.key, queue->entries[at - 1].key)) {
        queue->entries[at] = queue->entries[at - 1];
        at--;
    }
    queue->entries[at] = entry;
    queue->count++;
}
