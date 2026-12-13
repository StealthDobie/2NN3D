/* Checks bounded quality transitions and recovery under a changing workload. */

#include "nn3d/quality.h"
#include "test.h"

/* Feed identical samples and leave the resulting level available to the caller. */
static quality_level_t test_quality_feed(quality_t *quality, size_t count, uint64_t elapsed_ns);

/* Exercise each budget with controlled sustained overload and recovery. */
static void test_quality_budget(uint64_t budget_ns);

void test_quality_run(void)
{
    test_quality_budget(8333333);
    test_quality_budget(16666667);
    quality_t quality = {0};
    quality_init(&quality, 0);
    test_check(test_quality_feed(&quality, 400, UINT64_MAX) == QUALITY_HIGH,
               "disabled policy ignores overload");
}

static quality_level_t test_quality_feed(quality_t *quality, size_t count, uint64_t elapsed_ns)
{
    for (size_t i = 0; i < count; ++i)
        quality_sample(quality, elapsed_ns);
    return quality->level;
}

static void test_quality_budget(uint64_t budget_ns)
{
    quality_t quality = {0};
    quality_init(&quality, budget_ns);
    uint64_t slow = budget_ns + 1;
    test_check(test_quality_feed(&quality, 23, slow) == QUALITY_HIGH, "brief overload is stable");
    test_check(quality_sample(&quality, budget_ns) == QUALITY_HIGH, "budget does not overload");
    test_check(test_quality_feed(&quality, 23, slow) == QUALITY_HIGH, "budget clears overload run");
    test_check(quality_sample(&quality, 0) == QUALITY_HIGH, "absent measurement has no effect");
    test_check(quality_sample(&quality, slow) == QUALITY_BALANCED, "sustained workload reduces tier");
    test_check(test_quality_feed(&quality, 47, slow) == QUALITY_BALANCED, "settle before next step");
    test_check(quality_sample(&quality, slow) == QUALITY_LOW, "second step reaches low");
    test_check(test_quality_feed(&quality, 480, slow) == QUALITY_LOW, "minimum tier stays bounded");
    test_check(test_quality_feed(&quality, 119, 1) == QUALITY_LOW, "recovery is slower");
    test_check(quality_sample(&quality, budget_ns * 9 / 10) == QUALITY_LOW, "dead band resets run");
    test_check(test_quality_feed(&quality, 120, 1) == QUALITY_BALANCED, "measured headroom restores");
    test_check(test_quality_feed(&quality, 144, 1) == QUALITY_HIGH, "headroom restores full quality");
    test_check(test_quality_feed(&quality, 480, 1) == QUALITY_HIGH, "maximum tier stays bounded");
    quality_sample(&quality, slow);
    quality_init(&quality, budget_ns);
    test_check(test_quality_feed(&quality, 23, slow) == QUALITY_HIGH, "reset clears timing history");
}
