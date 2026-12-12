/* render_samples.c: choose a sample count shared by both framebuffer formats. */

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>

#include "nn3d/render_samples.h"

/* True if both borrowed lists contain a count within the device limit. */
static bool render_has_shared_count(const render_sample_counts_t *counts, int32_t samples,
                                    int32_t maximum);

/* True if a borrowed format list contains the requested count. */
static bool render_has_count(const int32_t *list, int32_t samples);

int32_t render_choose_samples(const render_sample_counts_t *counts, int32_t requested,
                              int32_t maximum)
{
    if (counts == NULL || (requested != RENDER_MSAA_2X && requested != RENDER_MSAA_4X))
        return 0;
    if (render_has_shared_count(counts, requested, maximum))
        return requested;
    int32_t other = requested == RENDER_MSAA_2X ? RENDER_MSAA_4X : RENDER_MSAA_2X;
    return render_has_shared_count(counts, other, maximum) ? other : 0;
}

static bool render_has_shared_count(const render_sample_counts_t *counts, int32_t samples,
                                    int32_t maximum)
{
    assert(counts != NULL);
    return samples <= maximum && render_has_count(counts->color, samples) &&
           render_has_count(counts->depth, samples);
}

static bool render_has_count(const int32_t *list, int32_t samples)
{
    assert(list != NULL && samples > 0);
    for (size_t i = 0; i < RENDER_SAMPLE_COUNTS && list[i] > 0; i++) {
        if (samples == list[i])
            return true;
    }
    return false;
}
