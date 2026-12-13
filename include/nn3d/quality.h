#ifndef NN_QUALITY_H
#define NN_QUALITY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    QUALITY_LOW = 0,
    QUALITY_BALANCED,
    QUALITY_HIGH
} quality_level_t;

#define QUALITY_BUDGET_120_NS UINT64_C(8333333)
#define QUALITY_BUDGET_60_NS UINT64_C(16666667)

/* Caller-owned policy. Initialize before sampling. */
typedef struct {
    uint64_t budget_ns;
    quality_level_t level;
    uint32_t slow_history;
    size_t work_count;
    size_t fast_count;
    size_t cooldown;
    size_t cadence_count;
    size_t cadence_misses;
    bool prefer_120;
    bool cadence_ready;
} quality_t;

typedef struct {
    uint64_t cadence_ns; /* Interval between frame starts, including presentation waits. */
    uint64_t cpu_ns; /* Scene submission, excluding presentation waits. */
    uint64_t gpu_ns;
    bool gpu_supported;
    bool gpu_fresh; /* This draw collected a newly completed timing query. */
} quality_frame_t;

/* Reset to high quality. A zero budget leaves adaptation disabled. */
void quality_init(quality_t *quality, uint64_t budget_ns);

/* Start at 120 Hz. Sustained cadence misses can switch this run to the 60 Hz budget. */
void quality_init_auto120(quality_t *quality);

/* Forget timing evidence across a pause or discontinuity. Keep the current tier and budget. */
void quality_interrupt(quality_t *quality);

/* Supply a completed workload sample in nanoseconds. Zero is ignored.
 * Sustained overload in a bounded window reduces quality.
 * Restoration takes longer and requires spare time. Returns the level for the next frame. */
quality_level_t quality_sample(quality_t *quality, uint64_t elapsed_ns);

/* Observe cadence separately from scene work. A cached GPU value never counts as new work. */
quality_level_t quality_sample_frame(quality_t *quality, quality_frame_t frame);

#endif /* NN_QUALITY_H */
