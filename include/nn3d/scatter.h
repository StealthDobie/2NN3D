#ifndef NN_SCATTER_H
#define NN_SCATTER_H

#include "nn3d/mat.h"
#include "nn3d/terrain.h"

typedef enum {
    SCATTER_OK = 0,
    SCATTER_ERR_ARG,
    SCATTER_ERR_LIMIT
} scatter_status_t;

/* Two vec4 attributes. Scale is positive and uniform. The yaw is about world +Y. */
typedef struct {
    vec3_t position;
    float yaw_rad;
    float scale;
    vec3_t tint;
} instance_t;

/* Nonempty contiguous span. The sphere bounds instance origins in world space.
 * max_scale bounds the scale of every instance in this cell. */
typedef struct {
    size_t first, count;
    vec3_t centre;
    float radius_m;
    float max_scale;
} instance_cell_t;

typedef struct {
    vec3_t point;
    float radius_m; /* Horizontal exclusion, independent of elevation. */
} scatter_exclusion_t;

/* One kind per call. density_m2 is the target number per square metre before filtering.
 * min_up and max_up are the inclusive Y components of terrain_normal, in [0, 1].
 * The number of grid positions per axis is floor(terrain width * sqrt(density_m2)).
 * cell_side groups that many positions per cell edge. Partial edge cells are allowed. */
typedef struct {
    uint32_t seed;
    size_t cell_side;
    float density_m2;
    float min_gap_m;
    float min_height_m, max_height_m;
    float min_up, max_up;
    float min_scale, max_scale;
    vec3_t tint;
    const scatter_exclusion_t *exclusions;
    size_t exclusion_count;
} scatter_kind_t;

typedef struct {
    instance_t *instances;
    size_t capacity, count;
    instance_cell_t *cells;
    size_t cell_capacity, cell_count;
} scatter_buffer_t;

/* Writes deterministic jittered samples in cell order into caller storage.
 * Returns SCATTER_ERR_ARG for invalid inputs or an infeasible minimum gap.
 * Limits the grid to 4096 per axis. Exceeding a limit or either capacity returns
 * SCATTER_ERR_LIMIT. Counts are zero on failure, storage contents then unspecified. */
scatter_status_t scatter_generate(scatter_buffer_t *out, const terrain_t *terrain,
                                  scatter_kind_t kind);

/* Conservative cell rejection. extent_m is the unscaled mesh radius plus maximum
 * deformation. The distance gate uses instance origins. Zero disables the gate. */
bool scatter_visible(instance_cell_t cell, mat4_t view_proj, vec3_t eye, float extent_m,
                     float max_distance_m);

#endif /* NN_SCATTER_H */
