/* Checks bounded quality and cadence adaptation under changing workloads. */

#include "nn3d/quality.h"
#include "test.h"

/* Repeat one observation and return the resulting tier. */
static quality_level_t test_quality_feed(quality_t *quality, size_t count, uint64_t elapsed_ns);

/* Exercise tier changes and recovery against a fixed budget. */
static void test_quality_budget(uint64_t budget_ns);

/* Cached GPU values stay visible to profiling without driving adaptation. */
static void test_quality_gpu(void);

/* Verify initial cadence classification, late fallback, and an explicit 60 Hz budget. */
static void test_quality_cadence(void);

/* Verify cadence fallback with sparse GPU observations and very slow frames. */
static void test_quality_sparse_cadence(void);

/* Preserve real workload across pending GPU queries on long frames. */
static void test_quality_delayed_long_gpu(void);

void test_quality_run(void)
{
    test_quality_budget(QUALITY_BUDGET_120_NS);
    test_quality_budget(QUALITY_BUDGET_60_NS);
    test_quality_gpu();
    test_quality_cadence();
    test_quality_sparse_cadence();
    test_quality_delayed_long_gpu();
    quality_t quality = {0};
    quality_init(&quality, 0);
    test_check(test_quality_feed(&quality, 400, UINT64_MAX) == QUALITY_HIGH,
               "disabled policy preserves high");
}

static quality_level_t test_quality_feed(quality_t *quality, size_t count, uint64_t elapsed_ns)
{
    for (size_t i = 0; i < count; i++)
        quality_sample(quality, elapsed_ns);
    return quality->level;
}

static void test_quality_budget(uint64_t budget_ns)
{
    quality_t quality = {0};
    quality_init(&quality, budget_ns);
    uint64_t slow = budget_ns + 1;
    test_check(test_quality_feed(&quality, 23, slow) == QUALITY_HIGH, "brief overload is stable");
    test_check(quality_sample(&quality, budget_ns) == QUALITY_HIGH, "one near-budget frame");
    test_check(quality_sample(&quality, 0) == QUALITY_HIGH, "absent measurement has no effect");
    test_check(test_quality_feed(&quality, 8, slow) == QUALITY_BALANCED,
               "intermittent near-budget frames do not mask sustained overload");
    test_check(test_quality_feed(&quality, 55, slow) == QUALITY_BALANCED, "settle before next step");
    test_check(quality_sample(&quality, slow) == QUALITY_LOW, "second step reaches low");
    test_check(test_quality_feed(&quality, 480, slow) == QUALITY_LOW, "minimum tier stays bounded");
    test_check(test_quality_feed(&quality, 119, 1) == QUALITY_LOW, "recovery is slower");
    test_check(quality_sample(&quality, budget_ns * 9 / 10) == QUALITY_LOW, "dead band resets run");
    test_check(test_quality_feed(&quality, 120, 1) == QUALITY_BALANCED, "measured headroom restores");
    test_check(test_quality_feed(&quality, 144, 1) == QUALITY_HIGH, "headroom restores full quality");
    test_check(test_quality_feed(&quality, 480, 1) == QUALITY_HIGH, "maximum tier stays bounded");
    quality_sample(&quality, slow);
    quality_init(&quality, budget_ns);
    test_check(test_quality_feed(&quality, 31, slow) == QUALITY_HIGH, "reset clears timing history");
}

static void test_quality_gpu(void)
{
    quality_t quality = {0};
    quality_init(&quality, QUALITY_BUDGET_60_NS);
    quality_frame_t frame = {
        .cpu_ns = 1, .gpu_ns = QUALITY_BUDGET_60_NS + 1,
        .gpu_supported = true, .gpu_fresh = true
    };
    quality_sample_frame(&quality, frame);
    frame.gpu_fresh = false;
    for (size_t i = 0; i < 96; i++)
        quality_sample_frame(&quality, frame);
    test_check(quality.level == QUALITY_HIGH, "repeated cached GPU value counts once");

    for (size_t i = 0; i < 31; i++) {
        frame.gpu_fresh = false;
        quality_sample_frame(&quality, frame);
        frame.gpu_fresh = true;
        quality_sample_frame(&quality, frame);
    }
    test_check(quality.level == QUALITY_BALANCED, "fresh delayed GPU samples count toward overload");
}

static void test_quality_cadence(void)
{
    quality_t quality = {0};
    quality_init_auto120(&quality);
    quality_frame_t frame = {
        .cadence_ns = QUALITY_BUDGET_60_NS,
        .cpu_ns = QUALITY_BUDGET_120_NS / 2
    };
    for (size_t i = 0; i < 47; i++)
        quality_sample_frame(&quality, frame);
    test_check(quality.budget_ns == QUALITY_BUDGET_120_NS && quality.level == QUALITY_HIGH,
               "startup observes cadence before reducing quality");
    quality_sample_frame(&quality, frame);
    test_check(quality.budget_ns == QUALITY_BUDGET_60_NS && quality.level == QUALITY_HIGH,
               "compositor-limited cadence selects 60 Hz at full quality");

    frame = (quality_frame_t){.cadence_ns = QUALITY_BUDGET_120_NS, .cpu_ns = 1};
    for (size_t i = 0; i < 480; i++)
        quality_sample_frame(&quality, frame);
    test_check(quality.budget_ns == QUALITY_BUDGET_60_NS, "fallback stays pinned for this run");

    quality_init_auto120(&quality);
    for (size_t i = 0; i < 48; i++) {
        frame.cadence_ns = i % 4 == 0 ? QUALITY_BUDGET_60_NS : QUALITY_BUDGET_120_NS;
        quality_sample_frame(&quality, frame);
    }
    test_check(quality.budget_ns == QUALITY_BUDGET_120_NS,
               "intermittent missed presentation does not switch target");
    frame.cadence_ns = QUALITY_BUDGET_60_NS;
    frame.cpu_ns = QUALITY_BUDGET_120_NS / 2;
    for (size_t i = 0; i < 48; i++)
        quality_sample_frame(&quality, frame);
    test_check(quality.budget_ns == QUALITY_BUDGET_60_NS,
               "cadence can fall back after successful startup at 120 Hz");

    quality_init_auto120(&quality);
    frame = (quality_frame_t){.cadence_ns = QUALITY_BUDGET_60_NS, .cpu_ns = 11000000};
    for (size_t i = 0; i < 48; i++)
        quality_sample_frame(&quality, frame);
    test_check(quality.budget_ns == QUALITY_BUDGET_120_NS && quality.level == QUALITY_BALANCED,
               "expensive high tier tries balanced before falling back");
    frame = (quality_frame_t){.cadence_ns = QUALITY_BUDGET_120_NS, .cpu_ns = 7000000};
    for (size_t i = 0; i < 192; i++)
        quality_sample_frame(&quality, frame);
    test_check(quality.budget_ns == QUALITY_BUDGET_120_NS && quality.level == QUALITY_BALANCED,
               "balanced sustains 120 Hz with adequate workload");

    quality_init_auto120(&quality);
    frame = (quality_frame_t){.cadence_ns = QUALITY_BUDGET_60_NS, .cpu_ns = 11000000};
    for (size_t i = 0; i < 192; i++)
        quality_sample_frame(&quality, frame);
    test_check(quality.budget_ns == QUALITY_BUDGET_60_NS && quality.level == QUALITY_LOW,
               "slow work at every tier ultimately falls back");

    quality_init_auto120(&quality);
    frame = (quality_frame_t){.cadence_ns = QUALITY_BUDGET_60_NS, .gpu_supported = true};
    for (size_t i = 0; i < 48; i++)
        quality_sample_frame(&quality, frame);
    test_check(quality.budget_ns == QUALITY_BUDGET_60_NS && quality.level == QUALITY_HIGH,
               "missing GPU work evidence cannot postpone fallback indefinitely");

    quality_init(&quality, QUALITY_BUDGET_60_NS);
    frame = (quality_frame_t){.cadence_ns = QUALITY_BUDGET_120_NS, .cpu_ns = 1};
    for (size_t i = 0; i < 480; i++)
        quality_sample_frame(&quality, frame);
    test_check(quality.budget_ns == QUALITY_BUDGET_60_NS && quality.level == QUALITY_HIGH,
               "explicit 60 Hz uses its fixed budget even with faster cadence");
}

static void test_quality_sparse_cadence(void)
{
    quality_t quality = {0};
    quality_init_auto120(&quality);
    quality_frame_t frame = {
        .cadence_ns = QUALITY_BUDGET_60_NS, .cpu_ns = 1000000, .gpu_supported = true
    };
    for (size_t i = 0; i < 48; i++) {
        frame.gpu_fresh = i % 3 == 0;
        frame.gpu_ns = 11000000;
        quality_sample_frame(&quality, frame);
    }
    test_check(quality.budget_ns == QUALITY_BUDGET_120_NS && quality.level == QUALITY_BALANCED,
               "16 fresh over-budget GPU observations qualify for a leaner tier");

    quality_init_auto120(&quality);
    for (size_t i = 0; i < 48; i++) {
        frame.gpu_fresh = i % 2 == 0;
        frame.gpu_ns = i == 0 ? 7000000 : 11000000;
        quality_sample_frame(&quality, frame);
    }
    test_check(quality.budget_ns == QUALITY_BUDGET_120_NS && quality.level == QUALITY_BALANCED,
               "one fast GPU observation does not hide 23 slow results");

    quality_init_auto120(&quality);
    frame = (quality_frame_t){.cadence_ns = 112000000, .cpu_ns = 1000000};
    for (size_t i = 0; i < 96; i++)
        quality_sample_frame(&quality, frame);
    test_check(quality.budget_ns == QUALITY_BUDGET_120_NS && quality.level == QUALITY_HIGH,
               "long presentation gaps with light work do not drive adaptation");

    frame.cpu_ns = 110000000;
    for (size_t i = 0; i < 48; i++)
        quality_sample_frame(&quality, frame);
    test_check(quality.budget_ns == QUALITY_BUDGET_120_NS && quality.level == QUALITY_BALANCED,
               "long cadence with long work tries a leaner tier");
    for (size_t i = 0; i < 144; i++)
        quality_sample_frame(&quality, frame);
    test_check(quality.budget_ns == QUALITY_BUDGET_60_NS && quality.level == QUALITY_LOW,
               "persistent long work falls back after trying the available tiers");
}

static void test_quality_delayed_long_gpu(void)
{
    quality_t quality = {0};
    quality_init_auto120(&quality);
    quality_frame_t frame = (quality_frame_t){
        .cadence_ns = 112000000, .cpu_ns = 1000000, .gpu_ns = 110000000, .gpu_supported = true
    };
    for (size_t i = 0; i < 96; i++) {
        frame.gpu_fresh = i % 2 == 0;
        quality_sample_frame(&quality, frame);
    }
    test_check(quality.budget_ns == QUALITY_BUDGET_120_NS && quality.level == QUALITY_BALANCED,
               "pending results preserve measured long GPU workload evidence");
}
