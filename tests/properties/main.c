/* Runs each property from the requested seed and reports it before even a debug assertion. */

#include <assert.h>
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

#include "property.h"

enum { PROPERTY_LEFT = 13, PROPERTY_RIGHT = 17, PROPERTY_LAST = 5, PROPERTY_MANTISSA_SHIFT = 8 };
static const float PROPERTY_UNIT = 0x1p-24f;

/* The C runtime supplies the nonzero 32-bit test seed in argv[1]. */
int main(int argc, char **argv)
{
    if (argc != 2)
        return 1;
    char *end = NULL;
    errno = 0;
    uintmax_t value = strtoumax(argv[1], &end, 0);
    if (errno != 0 || *end != '\0' || value == 0 || value > UINT32_MAX || argv[1][0] == '-')
        return 1;
    uint32_t seed = (uint32_t)value;
    printf("Property seed 0x%08" PRIx32 "\n", seed);
    fflush(stdout);
    if (!property_scene(seed) || !property_physics(seed) || !property_math(seed)) {
        fprintf(stderr, "Property failed for seed 0x%08" PRIx32 "\n", seed);
        return 1;
    }
    return 0;
}

uint32_t property_next(property_rng_t *rng)
{
    assert(rng != NULL && rng->state != 0);
    uint32_t word = rng->state;
    word ^= word << PROPERTY_LEFT;
    word ^= word >> PROPERTY_RIGHT;
    word ^= word << PROPERTY_LAST;
    rng->state = word;
    return word;
}

float property_float(property_rng_t *rng, float low, float high)
{
    assert(low <= high);
    float unit = (float)(property_next(rng) >> PROPERTY_MANTISSA_SHIFT) * PROPERTY_UNIT;
    return low + (high - low) * unit;
}
