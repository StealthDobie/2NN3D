#ifndef NN_LIGHT_H
#define NN_LIGHT_H

#include <stdbool.h>
#include <stddef.h>

#include "nn3d/mat.h"

/* These literals are also stringified into the mesh fragment program. */
#define LIGHTS_PER_DRAW 8
#define LIGHT_MIN_DISTANCE_M 0.01

typedef enum {
    LIGHT_POINT,
    LIGHT_SPOT
} light_type_t;

/* World space, linear RGB. Intensity is the relative irradiance at one metre before
 * the range window. For a spot, direction points away from the emitter and the angles
 * are half angles in radians. A point ignores the direction and both angles. */
typedef struct {
    light_type_t type;
    vec3_t position;
    vec3_t direction;
    vec3_t color;
    float intensity;
    float range_m;
    float inner_rad;
    float outer_rad;
} light_t;

/* Borrowed for the view. A zero count ignores the array, including a NULL pointer. */
typedef struct {
    const light_t *lights;
    size_t count;
} light_list_t;

/* True for a finite, nonnegative light with positive range and finite RGB after scaling.
 * A spot needs a finite nonzero direction and distinct cone cosines with
 * 0 <= inner < outer <= pi/2. */
bool light_is_valid(const light_t *light);

/* True for an empty list or a representable array of valid lights. Validate once before
 * selecting from the same borrowed list for multiple meshes. */
bool light_list_is_valid(light_list_t list);

/* Smoothly windowed inverse square. Caps the singularity at 1 cm. A negative distance,
 * nonpositive range, nonfinite input or distance at or beyond range returns zero. */
float light_attenuation(float distance_m, float range_m);

/* Smooth cone factor for the cosine between the spot axis and the outgoing ray.
 * Pass a valid light. A point returns one. A NULL light or nonfinite cosine returns zero. */
float light_cone(const light_t *light, float cosine);

/* Writes up to LIGHTS_PER_DRAW indices into a validated list. The mesh's local sphere
 * is centred at its origin. Touching range spheres qualify, ordered by world distance
 * to the mesh centre, then input order. Skips invalid ranges. Returns zero for a missing
 * array or bad radius. */
size_t light_select(size_t *out_indices, light_list_t list, mat4_t world, float radius_m);

#endif /* NN_LIGHT_H */
