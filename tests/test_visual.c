/* test_visual.c: exercise settings validation across scene node lifetimes. */

#include <assert.h>
#include <math.h>

#include "nn3d/visual.h"
#include "test.h"

/* Probe invalid global values against a required borrowed scene. */
static void test_visual_ranges(const scene_t *scene, visual_settings_t visual);

/* Check a pair of borrowed node overrides against the required scene. */
static void test_visual_pair(const scene_t *scene, nn_ref_t first, nn_ref_t second);

/* Reuse a slot in the borrowed scene. Report stale surface inheritance as failure. */
static void test_visual_reuse(scene_t *scene, nn_ref_t original);

void test_visual_run(void)
{
    scene_t scene = {0};
    scene_status_t status = scene_init(&scene);
    if (!test_check(status == SCENE_OK, "visual scene init"))
        return;
    visual_settings_t visual = visual_defaults();
    test_check(visual_is_valid(&visual, &scene), "default visual mix is valid");
    test_check(visual.preset == REFLECTION_QUALITY, "visual default reflection mode");
    test_check(visual.shoulder == 0 && !visual.false_color, "opt-in highlight tools");
    test_check(!visual_is_valid(NULL, &scene), "missing visual mix");
    test_check(visual_surface_for(NULL, NN_REF_NONE) == NULL, "disabled visual surface");
    test_visual_ranges(&scene, visual);
    float *gains[] = {
        &visual.surface.microrelief, &visual.surface.crevice, &visual.surface.bounce,
        &visual.surface.probes, &visual.absorption, &visual.shallows, &visual.volumetrics,
        &visual.cloudshadow, &visual.adaptation, &visual.diffusion
    };
    for (size_t i = 0; i < sizeof(gains) / sizeof(gains[0]); ++i) {
        test_check(*gains[i] == 0, "legacy scenes leave advanced lighting off");
        *gains[i] = NAN;
        test_check(!visual_is_valid(&visual, &scene), "reject nonfinite lighting input");
        *gains[i] = 1;
        test_check(visual_is_valid(&visual, &scene), "accept maximum lighting gain");
    }

    nn_ref_t nodes[2] = {0};
    for (size_t i = 0; i < sizeof(nodes) / sizeof(nodes[0]); ++i) {
        size_t slot = NN_NONE;
        status = scene_add(&scene, &slot, NN_NONE);
        if (!test_check(status == SCENE_OK, "visual scene object"))
            return;
        status = scene_capture_ref(&scene, &nodes[i], slot);
        if (!test_check(status == SCENE_OK, "visual object reference"))
            return;
    }
    test_visual_pair(&scene, nodes[0], nodes[1]);
    test_visual_reuse(&scene, nodes[0]);
}

static void test_visual_ranges(const scene_t *scene, visual_settings_t visual)
{
    assert(scene);
    assert(visual_is_valid(&visual, scene));
    visual_settings_t invalid = visual;
    invalid.glare = NAN;
    test_check(!visual_is_valid(&invalid, scene), "reject undefined camera glare");
    invalid = visual;
    invalid.shoulder = NAN;
    test_check(!visual_is_valid(&invalid, scene), "reject undefined shoulder");
    invalid.shoulder = 2;
    test_check(!visual_is_valid(&invalid, scene), "reject excessive shoulder");
    invalid = visual;
    invalid.ripple = INFINITY;
    test_check(!visual_is_valid(&invalid, scene), "reject infinite ripple amplitude");
    invalid = visual;
    invalid.fill = -1;
    test_check(!visual_is_valid(&invalid, scene), "reject negative fill light");
    invalid = visual;
    invalid.surface.beads = 2;
    test_check(!visual_is_valid(&invalid, scene), "reject excessive droplet gain");
    invalid = visual;
    invalid.override_count = 1;
    test_check(!visual_is_valid(&invalid, scene), "reject absent override storage");
}

static void test_visual_pair(const scene_t *scene, nn_ref_t first, nn_ref_t second)
{
    assert(scene);
    assert(first.slot != second.slot);
    visual_settings_t visual = visual_defaults();
    visual_override_t edits[] = {
        {.node = first, .surface = {.wet = 1}},
        {.node = second, .surface = {.wet = 0}}
    };
    visual.overrides = edits;
    visual.override_count = 1;
    test_check(visual_is_valid(&visual, scene), "one overridden material");
    test_check(visual_surface_for(&visual, second) == &visual.surface, "inherit scene material");
    visual.override_count = sizeof(edits) / sizeof(edits[0]);
    test_check(visual_is_valid(&visual, scene), "two distinct overridden materials");
    test_check(visual_surface_for(&visual, first) == &edits[0].surface, "first node override");
    test_check(visual_surface_for(&visual, second) == &edits[1].surface, "second node override");
    edits[1].surface.traced = NAN;
    test_check(!visual_is_valid(&visual, scene), "reject invalid second override");
    edits[1] = edits[0];
    test_check(!visual_is_valid(&visual, scene), "reject duplicate override");
}

static void test_visual_reuse(scene_t *scene, nn_ref_t original)
{
    assert(scene);
    assert(original.slot < scene->count);
    visual_settings_t visual = visual_defaults();
    visual_override_t edit = {.node = original, .surface = {.wet = 1}};
    visual.overrides = &edit;
    visual.override_count = 1;
    scene_status_t status = scene_remove(scene, original.slot);
    if (!test_check(status == SCENE_OK, "remove edited node"))
        return;
    size_t slot = NN_NONE;
    status = scene_add(scene, &slot, NN_NONE);
    if (!test_check(status == SCENE_OK && slot == original.slot, "replace edited node"))
        return;
    test_check(!visual_is_valid(&visual, scene), "reject stale material on reused slot");
    status = scene_capture_ref(scene, &edit.node, slot);
    if (!test_check(status == SCENE_OK, "rebind edited node"))
        return;
    test_check(visual_is_valid(&visual, scene), "accept fresh material binding");
    test_check(visual_surface_for(&visual, original) == &visual.surface,
               "old handle cannot select replacement's override");
}
