#ifndef NN_TEST_PROPERTY_H
#define NN_TEST_PROPERTY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Each suite starts its own deterministic nonzero xorshift32 stream. */
typedef struct {
    uint32_t state;
} property_rng_t;

/* Advances one nonzero generator, returning a uniform-width word. */
uint32_t property_next(property_rng_t *rng);

/* Samples a float between low and high. */
float property_float(property_rng_t *rng, float low, float high);

/* Each suite returns false at the first discrepancy or if its guarded cases were never hit. */
bool property_scene(uint32_t seed);
bool property_physics(uint32_t seed);
bool property_math(uint32_t seed);

#endif /* NN_TEST_PROPERTY_H */
