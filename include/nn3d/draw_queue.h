#ifndef NN_DRAW_QUEUE_H
#define NN_DRAW_QUEUE_H

#include "nn3d/scene.h"

/* The high bit selects the blended layer. Full program, texture and mesh names are retained.
 * Depth is the signed distance along camera forward. Equal keys retain scene order. */
typedef struct {
    uint64_t layer_program;
    uint64_t texture_mesh;
    float depth_m;
} draw_key_t;

typedef struct {
    draw_key_t key;
    size_t node;
    mesh_t mesh;
    bool visible;
    bool caster;
} draw_entry_t;

/* Renderer-local history, never copied into a scene snapshot or simulation hash. */
typedef struct {
    uint64_t generation;
    uint32_t base_vao;
    size_t level;
    /* Store thresholds by value. The old borrowed descriptor may no longer exist. */
    float below_px[SCENE_MAX_LODS - 1];
} draw_history_t;

typedef struct {
    draw_entry_t entries[SCENE_MAX_NODES];
    draw_history_t history[SCENE_MAX_NODES];
    size_t count;
} draw_queue_t;

typedef struct {
    mat4_t view, projection;
    int32_t height_px;
    uint32_t program;
    bool shadows;
} draw_view_t;

/* Exact major radius of a projected sphere in a perspective view with square pixels.
 * centre is in view space, looking down -Z. Returns infinity across the eye plane. */
float draw_radius_px(vec3_t centre, float radius_m, float focal_px);

/* A fresh level uses the nominal thresholds. Subsequent samples use a five-percent band.
 * Pass SCENE_MAX_LODS when there is no prior level. NULL detail selects the base mesh. */
size_t draw_level(const scene_detail_t *detail, size_t previous, float radius_px);

/* Gather and sort one view into zero-initialized, reusable storage. The scene must remain
 * unchanged through submission. Off-camera casters stay in the list when shadows are on.
 * No allocation. A false return indicates an invalid view, scene or queue. */
bool draw_collect(draw_queue_t *queue, const scene_t *scene, draw_view_t view);

#endif /* NN_DRAW_QUEUE_H */
