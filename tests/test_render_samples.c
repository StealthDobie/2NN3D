/* test_render_samples.c: cover format choices without requiring WebGL. */

#include "nn3d/render_samples.h"
#include "test.h"

void test_render_samples_run(void)
{
    const render_sample_counts_t both = {.color = {4, 2}, .depth = {2, 4}};
    const render_sample_counts_t four = {.color = {4, 2}, .depth = {4}};
    const render_sample_counts_t two = {.color = {2}, .depth = {4, 2}};
    const render_sample_counts_t disjoint = {.color = {4}, .depth = {2}};
    test_check(render_choose_samples(&both, 2, 4) == 2, "exact 2x despite list order");
    test_check(render_choose_samples(&both, 4, 4) == 4, "exact 4x despite list order");
    test_check(render_choose_samples(&four, 2, 4) == 4, "depth rounds 2x up to 4x");
    test_check(render_choose_samples(&two, 4, 4) == 2, "colour limits 4x to 2x");
    test_check(render_choose_samples(&disjoint, 4, 4) == 0, "no shared sample count");
    test_check(render_choose_samples(&four, 2, 2) == 0, "fallback exceeds device limit");
    test_check(render_choose_samples(&both, 4, 2) == 2, "exact count exceeds device limit");
    test_check(render_choose_samples(&both, 0, 4) == 0, "off remains off");
    test_check(render_choose_samples(&both, 3, 4) == 0, "unknown count is invalid");
    test_check(render_choose_samples(NULL, 2, 4) == 0, "missing format lists");
}
