#ifndef NN_MIRROR_HISTORY_H
#define NN_MIRROR_HISTORY_H

#include "nn3d/render.h"

/* Snapshot budgets only. A larger valid scene still renders on every draw. */
enum {
    MIRROR_HISTORY_LIGHTS = 32,
    MIRROR_HISTORY_SKINS = 4,
    MIRROR_HISTORY_JOINTS = 64
};

/* A non-drawable slot retains no live fields beyond its flag. */
typedef struct {
    bool drawable;
    uint64_t generation;
    mat4_t world;
    mesh_t mesh;
    uint32_t texture;
    scene_material_t material;
    bool has_detail;
    scene_detail_t detail;
} mirror_history_node_t;

/* Only the first count entries belong to this pose. */
typedef struct {
    nn_ref_t node;
    size_t count;
    mat4_t matrices[MIRROR_HISTORY_JOINTS];
} mirror_history_skin_t;

/* No borrowed pointers survive the frame. Only a complete snapshot is reusable. */
typedef struct {
    bool valid;
    int32_t width_px;
    int32_t height_px;
    bool force_rgba8;
    uint64_t field_revision;
    float baked;
    float realtime;
    float traced;
    bool has_visual;
    float fill;
    float rim;
    float haze;
    float volumetrics;
    float cloudshadow;
    float cloud_phase;
    size_t wind_node_count;
    nn_ref_t wind_nodes[SCENE_MAX_NODES];
    visual_surface_t surface;
    size_t override_count;
    visual_override_t overrides[SCENE_MAX_NODES];
    render_env_t env;
    bool has_daylight;
    daylight_t daylight;
    bool has_sky;
    skybox_t sky;
    uint32_t probe;
    size_t light_count;
    light_t lights[MIRROR_HISTORY_LIGHTS];
    size_t node_count;
    mirror_history_node_t nodes[SCENE_MAX_NODES];
    size_t skin_count;
    mirror_history_skin_t skins[MIRROR_HISTORY_SKINS];
} mirror_history_t;

/* Compare the reflected content of a validated main pass with a borrowed snapshot.
 * Returns false for empty history or inputs outside the snapshot budgets. */
bool mirror_history_matches(const mirror_history_t *history, const render_pass_t *pass);

/* Replace a required snapshot after a successful capture of the borrowed main pass.
 * Clear eligibility when the inputs cannot be tracked completely. */
void mirror_history_store(mirror_history_t *history, const render_pass_t *pass);

#endif /* NN_MIRROR_HISTORY_H */
