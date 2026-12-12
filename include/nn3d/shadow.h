#ifndef NN_SHADOW_H
#define NN_SHADOW_H

#include <stdbool.h>

#include "nn3d/mat.h"

typedef enum {
    SHADOW_OK = 0,
    SHADOW_ERR_ARG = -1
} shadow_status_t;

enum { SHADOW_MIN_CASCADES = 2, SHADOW_MAX_CASCADES = 4, SHADOW_DEFAULT_SIZE = 1024 };

/* A directional shadow map covers a cube aligned with the light, centred on a world-space point.
 * radius_m is its half-width. bias is in normalized depth units. Strength in [0,1]
 * attenuates only direct illumination. Zero bypasses the pass and allocates nothing. */
typedef struct {
    vec3_t center;
    float radius_m;
    float bias;
    float strength;
    /* Zero cascades keeps the original fixed cube. Otherwise follow a rigid camera,
     * covering near_m through distance_m with 2 to 4 square tiles. split_blend mixes
     * uniform (0) and logarithmic (1) intervals. size_px is per tile, zero uses 1024.
     * The atlas needs two tile widths on each axis. Bias scales with texel size. */
    unsigned cascades, size_px;
    float distance_m, split_blend;
    bool debug_cascades;
} shadow_cfg_t;

typedef struct {
    mat4_t clip;
    vec3_t center; /* World-space centre including the light-facing caster extension. */
    float near_m, far_m;
    float radius_m, texel_m;
} shadow_slice_t;

typedef struct {
    shadow_slice_t slices[SHADOW_MAX_CASCADES];
} shadow_fit_t;

/* Snap each view slice to its own light grid. Extend the depth volume two radii
 * toward the light. camera is a rigid camera-to-world transform. The farthest
 * split cannot exceed the camera's far plane. Failure leaves out unchanged. */
shadow_status_t shadow_fit(shadow_fit_t *out, shadow_cfg_t cfg, vec3_t light_dir,
                           mat_perspective_t lens, mat4_t camera);

/* True for a valid cube or cascade configuration with a usable directional light. */
bool shadow_is_valid(shadow_cfg_t cfg, vec3_t light_dir);

/* Maps the world-space shadow cube to clip space. Invalid inputs return SHADOW_ERR_ARG. */
shadow_status_t shadow_projection(mat4_t *out, shadow_cfg_t cfg, vec3_t light_dir);

#endif /* NN_SHADOW_H */
