/* Separates graphics work from presentation cadence when adapting the scene. */

#include <assert.h>

#include "nn3d/quality.h"

enum {
    QUALITY_SLOW_WINDOW = 32,
    QUALITY_MIN_WORK_SAMPLES = 8,
    QUALITY_OVERLOAD_NUMERATOR = 3,
    QUALITY_OVERLOAD_DENOMINATOR = 4,
    QUALITY_FAST_FRAMES = 120,
    QUALITY_SETTLE_FRAMES = 24,
    QUALITY_HEADROOM_DIVISOR = 4,
    QUALITY_CADENCE_FRAMES = 48,
    QUALITY_CADENCE_MISSES = 36,
    QUALITY_CADENCE_TOLERANCE_DIVISOR = 8,
    QUALITY_CADENCE_GAP_FRAMES = 6
};

/* Clear work evidence and give the renderer time to settle after a tier change. */
static void quality_change(quality_t *quality, quality_level_t level);

/* Count over-budget observations in the fixed-size sliding window. */
static size_t quality_slow_count(uint32_t history);

/* Record one frame interval. Returns true when a full window misses the 120 Hz target. */
static bool quality_cadence_missed(quality_t *quality, uint64_t cadence_ns);

/* Update scene workload evidence without making a tier decision. */
static void quality_record_work(quality_t *quality, uint64_t elapsed_ns);

/* Choose the next tier from accumulated workload observations. */
static quality_level_t quality_choose(quality_t *quality);

/* Returns true if enough fresh observations confirm workload saturation. */
static bool quality_overloaded(const quality_t *quality);

void quality_init(quality_t *quality, uint64_t budget_ns)
{
    assert(quality != NULL);
    *quality = (quality_t){.budget_ns = budget_ns, .level = QUALITY_HIGH};
}

void quality_init_auto120(quality_t *quality)
{
    quality_init(quality, QUALITY_BUDGET_120_NS);
    quality->prefer_120 = true;
}

void quality_interrupt(quality_t *quality)
{
    assert(quality != NULL);
    quality->slow_history = 0;
    quality->work_count = 0;
    quality->fast_count = 0;
    quality->cadence_count = 0;
    quality->cadence_misses = 0;
    quality->cadence_ready = false;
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
    quality_record_work(quality, elapsed_ns);
    return quality_choose(quality);
}

static void quality_record_work(quality_t *quality, uint64_t elapsed_ns)
{
    uint64_t fast_limit = quality->budget_ns - quality->budget_ns / QUALITY_HEADROOM_DIVISOR;
    bool slow = elapsed_ns > quality->budget_ns;
    quality->slow_history = (quality->slow_history << 1) | (uint32_t)slow;
    if (quality->work_count < QUALITY_SLOW_WINDOW)
        quality->work_count++;
    quality->fast_count = elapsed_ns < fast_limit ? quality->fast_count + 1 : 0;
}

static quality_level_t quality_choose(quality_t *quality)
{
    if (quality->level != QUALITY_LOW && quality->work_count == QUALITY_SLOW_WINDOW &&
        quality_overloaded(quality)) {
        quality_change(quality, quality->level == QUALITY_HIGH ? QUALITY_BALANCED : QUALITY_LOW);
    } else if (quality->fast_count == QUALITY_FAST_FRAMES) {
        quality_change(quality, quality->level == QUALITY_LOW ? QUALITY_BALANCED : QUALITY_HIGH);
    }
    return quality->level;
}

quality_level_t quality_sample_frame(quality_t *quality, quality_frame_t frame)
{
    assert(quality != NULL);
    uint64_t elapsed = frame.cpu_ns;
    if (frame.gpu_fresh && frame.gpu_ns > elapsed)
        elapsed = frame.gpu_ns;
    /* A long interval with short work is a discontinuity. Keep evidence of genuinely slow work. */
    if (frame.cadence_ns > QUALITY_BUDGET_60_NS * QUALITY_CADENCE_GAP_FRAMES &&
        elapsed <= QUALITY_BUDGET_60_NS) {
        /* Pending GPU work cannot distinguish overload from a presentation gap. */
        if (!frame.gpu_supported || frame.gpu_fresh)
            quality_interrupt(quality);
        return quality->level;
    }
    /* Pending queries add no new evidence of GPU headroom. CPU overload still counts. */
    if (frame.gpu_supported && !frame.gpu_fresh && elapsed <= quality->budget_ns)
        elapsed = 0;
    if (!quality->prefer_120 || quality->budget_ns != QUALITY_BUDGET_120_NS)
        return quality_sample(quality, elapsed);

    if (quality->cooldown) {
        quality->cooldown--;
        return quality->level;
    }
    if (elapsed)
        quality_record_work(quality, elapsed);
    if (quality_cadence_missed(quality, frame.cadence_ns)) {
        if (quality->level != QUALITY_LOW && quality_overloaded(quality)) {
            quality_change(quality, quality->level == QUALITY_HIGH ? QUALITY_BALANCED : QUALITY_LOW);
        } else {
            quality->budget_ns = QUALITY_BUDGET_60_NS;
            quality_change(quality, quality->level);
        }
        return quality->level;
    }
    if (quality->cadence_ready && elapsed)
        return quality_choose(quality);
    return quality->level;
}

static void quality_change(quality_t *quality, quality_level_t level)
{
    assert(quality != NULL);
    quality->cooldown = quality->level == level ? 0 : QUALITY_SETTLE_FRAMES;
    quality->level = level;
    quality_interrupt(quality);
}

static size_t quality_slow_count(uint32_t history)
{
    size_t count = 0;
    while (history != 0) {
        history &= history - 1;
        count++;
    }
    return count;
}

static bool quality_overloaded(const quality_t *quality)
{
    return quality->work_count >= QUALITY_MIN_WORK_SAMPLES &&
           quality_slow_count(quality->slow_history) * QUALITY_OVERLOAD_DENOMINATOR >=
               quality->work_count * QUALITY_OVERLOAD_NUMERATOR;
}

static bool quality_cadence_missed(quality_t *quality, uint64_t cadence_ns)
{
    assert(quality != NULL);
    if (!cadence_ns)
        return false;
    quality->cadence_count++;
    if (cadence_ns > QUALITY_BUDGET_120_NS +
                     QUALITY_BUDGET_120_NS / QUALITY_CADENCE_TOLERANCE_DIVISOR)
        quality->cadence_misses++;
    if (quality->cadence_count < QUALITY_CADENCE_FRAMES)
        return false;
    bool missed = quality->cadence_misses >= QUALITY_CADENCE_MISSES;
    quality->cadence_ready = true;
    quality->cadence_count = 0;
    quality->cadence_misses = 0;
    return missed;
}
