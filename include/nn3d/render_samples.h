#ifndef NN_RENDER_SAMPLES_H
#define NN_RENDER_SAMPLES_H

#include <stdint.h>

enum {
    RENDER_MSAA_2X = 2,
    RENDER_MSAA_4X = 4,
    RENDER_SAMPLE_COUNTS = 16
};

/* Positive sample counts in any order. Unused entries at the end must be zero. */
typedef struct {
    int32_t color[RENDER_SAMPLE_COUNTS];
    int32_t depth[RENDER_SAMPLE_COUNTS];
} render_sample_counts_t;

/* Select the requested 2x or 4x count, falling back to the other shared count
 * within the device maximum. NULL lists, invalid requests or no match return zero. */
int32_t render_choose_samples(const render_sample_counts_t *counts, int32_t requested,
                              int32_t maximum);

#endif /* NN_RENDER_SAMPLES_H */
