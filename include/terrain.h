#ifndef NN_TERRAIN_H
#define NN_TERRAIN_H

#include <stdbool.h>

#include "mesh.h"
#include "vec.h"

enum {
    TERRAIN_GRID = 65,
    TERRAIN_CELLS = TERRAIN_GRID - 1
};

typedef enum {
    TERRAIN_OK = 0,
    TERRAIN_ERR_ARG = -1,
    TERRAIN_ERR_FILE = -2,
    TERRAIN_ERR_LIMIT = -3,
    TERRAIN_ERR_ALLOC = -4,
    TERRAIN_ERR_MESH = -5
} terrain_status_t;

/* height_m is indexed [iz * TERRAIN_GRID + ix], ix/iz increasing with +X/+Z.
 * outside_m is returned past the span. ready is false until a height fill. */
typedef struct {
    float height_m[TERRAIN_GRID * TERRAIN_GRID];
    float outside_m;
    bool ready;
} terrain_t;

/* Fills every sample with height_m. outside_m matches it. */
terrain_status_t terrain_init_flat(terrain_t *terrain, float height_m);

/* Loads an 8-bit image. Both dimensions must be TERRAIN_GRID.
 * Byte 255 maps to height_scale_m. Outside the span the height is 0. */
terrain_status_t terrain_load_height(terrain_t *terrain, const char *path, float height_scale_m);

/* Bilinear height in meters. Fails with TERRAIN_ERR_ARG on a NULL pointer. */
terrain_status_t terrain_height(const terrain_t *terrain, float *out_height_m, float x_m, float z_m);

/* Unit normal from central differences. Points mostly +Y on flat ground. */
terrain_status_t terrain_normal(const terrain_t *terrain, vec3_t *out_normal, float x_m, float z_m);

/* Builds a textured grid mesh. The first cell normal has positive Y.
 * Fails with TERRAIN_ERR_MESH when the upload fails. */
terrain_status_t terrain_upload(const terrain_t *terrain, mesh_t *out_mesh);

#endif /* NN_TERRAIN_H */
