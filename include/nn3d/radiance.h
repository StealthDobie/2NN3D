#ifndef NN_RADIANCE_H
#define NN_RADIANCE_H

#include <stddef.h>
#include <stdint.h>

#include "nn3d/texture.h"
#include "nn3d/vec.h"

/* Each sphere uses two fragment uniform vectors, shared by diffuse and specular rays. */
#define RADIANCE_MAX_SPHERES 4

typedef enum {
    RADIANCE_OK = 0,
    RADIANCE_ERR_ARG,
    RADIANCE_ERR_ALLOC,
    RADIANCE_ERR_GL,
    RADIANCE_ERR_LIMIT
} radiance_status_t;

/* A world-space approximation to a colored diffuse surface. Linear albedo is in [0,1].
 * Emission in [0,64] scales that color independently of sunlight. */
typedef struct {
    vec3_t center;
    float radius_m;
    vec3_t albedo;
    float emission;
} radiance_sphere_t;

/* Static irradiance is sampled over a cube. light_dir points along incoming sunlight.
 * sun is linear RGB intensity in [0,64]. Live rays use the current render pass sun.
 * Center and direction components must be within +/-1e6. A zero direction disables
 * sunlight. Radii and the cube half extent must be in [0.0001,1e6] meters. */
typedef struct {
    vec3_t center;
    float half_extent_m;
    vec3_t light_dir;
    vec3_t sun;
    size_t count;
    radiance_sphere_t spheres[RADIANCE_MAX_SPHERES];
} radiance_cfg_t;

/* Caller-owned, initially zero. Treat the contents as read-only after baking.
 * The field owns one GPU atlas. Do not copy a live field. */
typedef struct {
    texture_t atlas;
    radiance_cfg_t cfg;
    uint64_t revision;
} radiance_field_t;

/* Borrowed for one render. Set each strength independently in [0,1]. */
typedef struct {
    const radiance_field_t *field;
    float baked;
    float realtime;
    float traced;
} radiance_pass_t;

/* Private mesh shader locations cached once per linked program. */
typedef struct {
    int32_t controls;
    int32_t bounds;
    int32_t atlas;
    int32_t centers;
    int32_t colors;
} radiance_uniforms_t;

/* Precompute a diffuse light volume on the render thread. Requires caller-owned field
 * and one to four proxies. Rejects NULL, nonfinite, negative light or invalid bounds.
 * Failure to validate, allocate or upload leaves any previous bake intact. */
radiance_status_t radiance_bake(radiance_field_t *field, const radiance_cfg_t *cfg);

/* Release a field on the render thread. NULL and zero fields are harmless. */
void radiance_deinit(radiance_field_t *field);

/* Read the unique bake identity. A NULL pass or missing field returns zero. */
uint64_t radiance_revision(const radiance_pass_t *pass);

#endif /* NN_RADIANCE_H */
