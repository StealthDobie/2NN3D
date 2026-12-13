/* Selects a rendering level from timed work without reading a clock or allocating. */

#include <assert.h>

#include "nn3d/quality.h"

enum {
    QUALITY_SLOW_FRAMES = 24,
    QUALITY_FAST_FRAMES = 120,
    QUALITY_SETTLE_FRAMES = 24,
    QUALITY_HEADROOM_DIVISOR = 5
};

/* Move one level and clear the evidence from the old level. */
static void quality_change(quality_t *quality, quality_level_t level);

void quality_init(quality_t *quality, uint64_t budget_ns)
{
    assert(quality != NULL);
    *quality = (quality_t){.budget_ns = budget_ns, .level = QUALITY_HIGH};
}

quality_level_t quality_sample(quality_t *quality, uint64_t elapsed_ns)
{
    assert(quality != NULL);
    if (!quality->budget_ns || !elapsed_ns)
        return quality->level;
    if (quality->cooldown) {
        quality->cooldown--;
        return quality->level;
    }
    uint64_t fast_limit = quality->budget_ns - quality->budget_ns / QUALITY_HEADROOM_DIVISOR;
    quality->slow_count = elapsed_ns > quality->budget_ns ? quality->slow_count + 1 : 0;
    quality->fast_count = elapsed_ns < fast_limit ? quality->fast_count + 1 : 0;
    if (quality->slow_count == QUALITY_SLOW_FRAMES) {
        quality_level_t next = quality->level == QUALITY_HIGH ? QUALITY_BALANCED : QUALITY_LOW;
        quality_change(quality, next);
    }
    if (quality->fast_count == QUALITY_FAST_FRAMES) {
        quality_level_t next = quality->level == QUALITY_LOW ? QUALITY_BALANCED : QUALITY_HIGH;
        quality_change(quality, next);
    }
    return quality->level;
}

static void quality_change(quality_t *quality, quality_level_t level)
{
    assert(quality != NULL);
    quality->cooldown = quality->level == level ? 0 : QUALITY_SETTLE_FRAMES;
    quality->level = level;
    quality->slow_count = 0;
    quality->fast_count = 0;
}
