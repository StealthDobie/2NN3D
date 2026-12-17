#ifndef NN_MIRROR_H
#define NN_MIRROR_H

#include <stdbool.h>
#include <stdint.h>

#include "nn3d/reflection.h"
#include "nn3d/terrain.h"
#include "nn3d/texture.h"

typedef enum {
    MIRROR_OK = 0,
    MIRROR_ERR_ARG,
    MIRROR_ERR_ALLOC,
    MIRROR_ERR_RENDERER,
    MIRROR_ERR_SHADER,
    MIRROR_ERR_GL
} mirror_status_t;

/* One persistent GPU capture per horizontal surface, owned by the game. */
typedef struct mirror mirror_t;

/* One surface disturbance. Set active at impact, provide its world XZ position
 * in metres and record the surface clock in seconds. Only visual water uses it. */
typedef struct {
    vec3_t position;
    float time_s;
    bool active;
} mirror_tap_t;

/* Borrowed by render_draw. The square lies in XZ at center.y, facing up.
 * Zero-initialized preset selects Quality. half_extent_m must be positive.
 * Advance revision for edits to GPU data in place (textures, meshes, samplers,
 * detail tables). Visual settings replace preset and ripple_strength when present.
 * Ripples and displacement animate the receiver around the fixed capture plane. */
typedef struct {
    mirror_t *resource;
    reflection_preset_t preset;
    vec3_t center;
    float half_extent_m;
    uint64_t revision;
    float ripple_strength; /* [0, 1]. Zero gives a smooth mirror. */
    float time_s;
    mirror_tap_t tap;
} mirror_surface_t;

/* Lifetime counters plus dimensions of the most recent successful capture. */
typedef struct {
    uint64_t draws;
    uint64_t reuses;
    int32_t width_px;
    int32_t height_px;
} mirror_stats_t;

/* Create on the render thread with a current GL context. Rejects a NULL output.
 * Allocation, renderer or shader failure leaves *out NULL. */
mirror_status_t mirror_create(mirror_t **out);

/* Snapshot a centred terrain's heights for depth absorption and shallow transmission.
 * Borrow its live 2D albedo until replacement or mirror destruction. The texture must
 * match terrain_build_mesh UVs. Pass NULL terrain to remove the bed. Call on the render
 * thread with a current context. Invalid inputs or upload failure leave the old bed intact.
 * A mirror without a bed keeps its original deep colour at any visual setting. */
mirror_status_t mirror_set_bed(mirror_t *mirror, const terrain_t *terrain, texture_t albedo);

/* Read the borrowed mirror's counters. NULL returns zeroes. */
mirror_stats_t mirror_stats(const mirror_t *mirror);

/* Release an owned mirror before closing the window. NULL is harmless. */
void mirror_destroy(mirror_t *mirror);

#endif /* NN_MIRROR_H */
