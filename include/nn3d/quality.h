#ifndef NN_QUALITY_H
#define NN_QUALITY_H

#include <stddef.h>
#include <stdint.h>

typedef enum {
    QUALITY_LOW = 0,
    QUALITY_BALANCED,
    QUALITY_HIGH
} quality_level_t;

/* Caller-owned policy. Pass the desired frame budget to quality_init before sampling. */
typedef struct {
    uint64_t budget_ns;
    quality_level_t level;
    size_t slow_count;
    size_t fast_count;
    size_t cooldown;
} quality_t;

/* Reset to high quality. A zero budget leaves adaptation disabled. */
void quality_init(quality_t *quality, uint64_t budget_ns);

/* Supply a completed workload sample in nanoseconds. Zero is ignored.
 * A sustained workload above budget reduces quality quickly. Restoration takes
 * longer and requires spare time. Returns the level for the next frame. */
quality_level_t quality_sample(quality_t *quality, uint64_t elapsed_ns);

#endif /* NN_QUALITY_H */
