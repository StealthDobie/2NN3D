/* test_queue.c: the sort, culls and persistent LOD selection require no GL context. */

#include <assert.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "nn3d/draw_queue.h"
#include "test.h"

/* Keep test-only scene storage off the 64 KiB WebAssembly stack. */
typedef struct {
    scene_t scene;
    draw_queue_t queue;
} test_queue_fixture_t;

static const scene_detail_t TEST_QUEUE_LEVELS = {
    .count = 2,
    .levels = {
        {.mesh = {.vao = 7, .index_count = 6, .radius_m = 1}, .below_px = 20},
        {.mesh = {.vao = 8, .index_count = 3, .radius_m = 1}, .below_px = 10}
    }
};

/* Reset reusable caller storage before one queue scenario. */
static bool test_queue_reset(test_queue_fixture_t *fixture);

/* Check independent histories, caps, thresholds, viewport changes and single meshes. */
static void test_queue_presets(test_queue_fixture_t *fixture);

/* Select the mesh of the required one-node fixture. Zero identifies a failed collection. */
static uint32_t test_queue_mesh(test_queue_fixture_t *fixture, draw_view_t view, float depth);

/* Supplies a camera with a focal length of 100 drawable pixels. */
static draw_view_t test_queue_view(void);

/* Adds an origin-centred test sphere at the specified positive camera depth. */
static bool test_queue_item(scene_t *scene, float depth, uint32_t texture, scene_blend_t blend);

/* Checks full-width object names, stable ties and the separate transparent key order. */
static void test_queue_sort(test_queue_fixture_t *fixture);

/* Checks screen radius, distance, all detail levels, oscillation and node reuse. */
static void test_queue_detail(test_queue_fixture_t *fixture);

/* Verify the culling thresholds and nonuniform scales against one perspective view. */
static void test_queue_culls(scene_t *scene, draw_queue_t *queue, draw_view_t view,
                             const scene_detail_t *detail);

/* Replacement meshes and thresholds must not inherit a different node's history. */
static void test_queue_reuse(scene_t *scene, draw_queue_t *queue, draw_view_t view,
                             const scene_detail_t *detail);

/* Fill the queue with colliding texture groups, check stable ties and verify invalidation. */
static void test_queue_full(test_queue_fixture_t *fixture);

/* Tests the intersection of the colour and shadow lists. */
static void test_queue_shadows(test_queue_fixture_t *fixture);

void test_queue_run(void)
{
    test_queue_fixture_t *fixture = calloc(1, sizeof(*fixture));
    if (!test_check(fixture != NULL, "allocate queue test scene"))
        return;
    test_queue_sort(fixture);
    test_queue_full(fixture);
    test_queue_detail(fixture);
    test_queue_presets(fixture);
    test_queue_shadows(fixture);
    free(fixture);
}

static bool test_queue_reset(test_queue_fixture_t *fixture)
{
    assert(fixture != NULL);
    memset(&fixture->queue, 0, sizeof(fixture->queue));
    scene_status_t status = scene_init(&fixture->scene);
    return test_check(status == SCENE_OK, "reset live scene");
}

static draw_view_t test_queue_view(void)
{
    draw_view_t view = {.view = mat_identity(), .height_px = 200, .program = UINT32_MAX};
    mat_perspective_t lens = {.fov_y_rad = 1.57079633f, .aspect = 1, .near_m = 0.1f,
                              .far_m = 100};
    test_check(mat_perspective(&view.projection, lens) == MAT_OK, "queue projection");
    return view;
}

static bool test_queue_item(scene_t *scene, float depth, uint32_t texture, scene_blend_t blend)
{
    assert(scene != NULL);
    assert(depth > 0);
    mesh_t mesh = {.vao = UINT32_MAX, .index_count = 6, .radius_m = 1};
    scene_material_t material = {.blend = blend, .opacity = 0.5f};
    size_t node = NN_NONE;
    return test_add_root(scene, &node, vec_make(0, 0, -depth)) &&
           scene_set_drawable(scene, node, mesh, (texture_t){.id = texture}) == SCENE_OK &&
           scene_set_material(scene, node, material) == SCENE_OK;
}

static void test_queue_sort(test_queue_fixture_t *fixture)
{
    assert(fixture != NULL);
    if (!test_queue_reset(fixture))
        return;
    scene_t *scene = &fixture->scene;
    draw_queue_t *queue = &fixture->queue;
    if (!test_check(test_queue_item(scene, 2, 1, SCENE_BLENDED) &&
                    test_queue_item(scene, 9, UINT32_MAX, SCENE_OPAQUE) &&
                    test_queue_item(scene, 3, 1, SCENE_CUTOUT) &&
                    test_queue_item(scene, 6, UINT32_MAX, SCENE_BLENDED) &&
                    test_queue_item(scene, 5, UINT32_MAX, SCENE_OPAQUE) &&
                    test_queue_item(scene, 5, UINT32_MAX, SCENE_OPAQUE), "sort setup"))
        return;
    scene_update(scene);
    if (!test_check(draw_collect(queue, scene, test_queue_view()) == DRAW_OK && queue->count == 6,
                    "collect opaque and blended objects"))
        return;
    const size_t expected[] = {4, 5, 1, 2, 3, 0};
    for (size_t i = 0; i < queue->count; ++i) {
        test_check(queue->entries[i].node == expected[i], "state, stable ties and depth order");
    }
    test_check(queue->entries[1].key.texture_mesh == UINT64_MAX &&
               queue->entries[1].key.layer_program == UINT32_MAX, "preserve full object names");
}

static void test_queue_detail(test_queue_fixture_t *fixture)
{
    assert(fixture != NULL);
    if (!test_queue_reset(fixture))
        return;
    scene_t *scene = &fixture->scene;
    draw_queue_t *queue = &fixture->queue;
    draw_view_t view = test_queue_view();
    const scene_detail_t *detail = &TEST_QUEUE_LEVELS;
    if (!test_check(test_queue_item(scene, 10, 1, SCENE_OPAQUE) &&
                    scene_set_detail(scene, 0, detail) == SCENE_OK, "detail setup"))
        return;
    scene_update(scene);
    test_check(draw_level(detail, SCENE_MAX_LODS, 9.9f) == 2 &&
               draw_level(detail, 2, 24) == 0 && draw_level(detail, 0, 9) == 2,
               "select fresh and skip across two thresholds");
    size_t fine = 1;
    size_t coarse = 2;
    for (size_t i = 0; i < 100; i++) {
        float radius = i % 2 ? 10.1f : 9.9f;
        fine = draw_level(detail, fine, radius);
        coarse = draw_level(detail, coarse, radius);
        test_check(fine == 1 && coarse == 2, "one percent noise cannot switch either side");
    }
    test_queue_culls(scene, queue, view, detail);
    test_queue_reuse(scene, queue, view, detail);
    test_check(scene_set_detail(scene, 0, NULL) == SCENE_OK, "apply scene_set_detail");
}

static void test_queue_culls(scene_t *scene, draw_queue_t *queue, draw_view_t view,
                             const scene_detail_t *detail)
{
    assert(scene && queue);
    assert(detail != NULL);
    float radius = draw_radius_px(vec_make(0, 0, -10), 1, 100);
    test_check(fabsf(radius - 100 / sqrtf(99)) < 1e-5f &&
               draw_radius_px(vec_make(6, 0, -10), 1, 100) > radius &&
               isinf(draw_radius_px(vec_make(0, 0, -1), 1, 100)),
               "perspective projection accounts for off-axis and near-eye spheres");
    scene_detail_t limits = *detail;
    limits.min_radius_px = 11;
    test_check(scene_set_detail(scene, 0, &limits) == SCENE_OK &&
               draw_collect(queue, scene, view) == DRAW_OK && queue->count == 0,
               "small sphere culled");
    test_check(scene_set_scale(scene, 0, vec_make(2, 1, 1)) == SCENE_OK, "apply scene_set_scale");
    scene_update(scene);
    test_check(draw_collect(queue, scene, view) == DRAW_OK && queue->count == 1 &&
               queue->entries[0].mesh.vao == UINT32_MAX, "nonuniform scale keeps the sphere");
    scene_detail_t distant = {.max_distance_m = 9};
    test_check(scene_set_detail(scene, 0, &distant) == SCENE_OK &&
               draw_collect(queue, scene, view) == DRAW_OK && queue->count == 0, "distance cull");
    scene_detail_t boundary = {.max_distance_m = 10};
    test_check(scene_set_detail(scene, 0, &boundary) == SCENE_OK &&
               draw_collect(queue, scene, view) == DRAW_OK && queue->count == 1 &&
               queue->entries[0].mesh.vao == UINT32_MAX, "keep base mesh at the exact limit");
    test_check(scene_set_detail(scene, 0, detail) == SCENE_OK, "apply scene_set_detail");
}

static void test_queue_reuse(scene_t *scene, draw_queue_t *queue, draw_view_t view,
                             const scene_detail_t *detail)
{
    assert(scene && queue);
    assert(detail != NULL);
    test_check(scene_set_scale(scene, 0, vec_make(1, 1, 1)) == SCENE_OK, "apply scene_set_scale");
    test_check(scene_set_position(scene, 0, vec_make(0, 0, -12)) == SCENE_OK,
               "place first occupant in coarse range");
    scene_update(scene);
    test_check(draw_collect(queue, scene, view) == DRAW_OK && queue->entries[0].mesh.vao == 8,
               "first occupant switches to coarse detail");
    test_check(scene_remove(scene, 0) == SCENE_OK, "apply scene_remove");
    test_check(test_queue_item(scene, 10, 1, SCENE_OPAQUE) &&
               scene->nodes[0].detail == NULL && scene_set_detail(scene, 0, detail) == SCENE_OK,
               "reuse clears borrowed detail");
    scene_update(scene);
    test_check(draw_collect(queue, scene, view) == DRAW_OK && queue->entries[0].mesh.vao == 7,
               "replacement ignores previous generation's hysteresis");
    /* The same node can swap immutable descriptors without changing its base VAO.
     * The new threshold lies in the old dead band. Start from its nominal level. */
    scene_detail_t replacement = *detail;
    replacement.levels[1].below_px = 10.2f;
    test_check(scene_set_detail(scene, 0, &replacement) == SCENE_OK &&
               draw_collect(queue, scene, view) == DRAW_OK && queue->count == 1 &&
               queue->entries[0].mesh.vao == 8, "new thresholds discard old hysteresis");
    test_check(scene_set_detail(scene, 0, detail) == SCENE_OK &&
               draw_collect(queue, scene, view) == DRAW_OK && queue->count == 1 &&
               queue->entries[0].mesh.vao == 7, "restored thresholds select nominal level");
    scene_detail_t bad = *detail;
    bad.levels[1].below_px = 21;
    test_check(scene_set_detail(scene, 0, &bad) == SCENE_ERR_ARG &&
               scene->nodes[0].detail == detail, "reject unordered detail thresholds");
    scene_material_t invalid = {.blend = SCENE_BLENDED, .opacity = NAN};
    test_check(scene_set_material(scene, 0, invalid) == SCENE_ERR_ARG, "reject NaN opacity");
}

static void test_queue_full(test_queue_fixture_t *fixture)
{
    assert(fixture != NULL);
    if (!test_queue_reset(fixture))
        return;
    scene_t *scene = &fixture->scene;
    draw_queue_t *queue = &fixture->queue;
    /* The inverse of the multiplicative hash makes these names share an initial slot. */
    const uint32_t inverse = UINT32_C(340573321);
    size_t groups = (SCENE_MAX_NODES + 1) / 2;
    for (size_t i = 0; i < SCENE_MAX_NODES; ++i) {
        uint32_t id = inverse * (uint32_t)(i % groups + 1);
        bool added = test_queue_item(scene, 4, id, SCENE_OPAQUE);
        if (!test_check(added, "fill with repeated colliding textures"))
            return;
    }
    scene_update(scene);
    draw_view_t view = test_queue_view();
    bool collected = draw_collect(queue, scene, view) == DRAW_OK;
    if (!test_check(collected && queue->count == SCENE_MAX_NODES, "full capacity"))
        return;
    for (size_t i = 0; i < queue->count; ++i) {
        size_t expected = i / 2 + (i % 2) * groups;
        test_check(queue->entries[i].node == expected, "group by first use despite collisions");
    }
    scene_detail_t bad = {.count = SCENE_MAX_LODS};
    scene->nodes[scene->count - 1].detail = &bad;
    collected = draw_collect(queue, scene, view) == DRAW_OK;
    scene->nodes[scene->count - 1].detail = NULL;
    test_check(!collected && queue->count == 0, "failed view has no partial submissions");
}

static void test_queue_shadows(test_queue_fixture_t *fixture)
{
    assert(fixture != NULL);
    if (!test_queue_reset(fixture))
        return;
    scene_t *scene = &fixture->scene;
    draw_queue_t *queue = &fixture->queue;
    draw_view_t view = test_queue_view();
    if (!test_check(test_queue_item(scene, 3, 1, SCENE_BLENDED) &&
                    test_queue_item(scene, 4, 1, SCENE_CUTOUT) &&
                    test_queue_item(scene, 5, 1, SCENE_OPAQUE), "caster setup"))
        return;
    test_check(scene_set_position(scene, 1, vec_make(99, 0, -4)) == SCENE_OK,
               "move cutout outside the camera");
    test_check(scene_set_material(scene, 2, (scene_material_t){.no_shadow = true}) == SCENE_OK,
               "disable a visible caster");
    scene_update(scene);
    test_check(draw_collect(queue, scene, view) == DRAW_OK && queue->count == 2,
               "no shadow pass skips off-camera entries");
    view.shadows = true;
    test_check(draw_collect(queue, scene, view) == DRAW_OK && queue->count == 3 &&
               queue->entries[0].caster && !queue->entries[0].visible &&
               !queue->entries[1].caster && !queue->entries[2].caster,
               "keep off-camera cutouts and filter transparent or opted-out casters");
}

static uint32_t test_queue_mesh(test_queue_fixture_t *fixture, draw_view_t view, float depth)
{
    assert(fixture != NULL);
    assert(depth > 0);
    scene_t *scene = &fixture->scene;
    scene_status_t moved = scene_set_position(scene, 0, vec_make(0, 0, -depth));
    if (moved != SCENE_OK)
        return 0;
    scene_update(scene);
    draw_queue_t *queue = &fixture->queue;
    draw_status_t status = draw_collect(queue, scene, view);
    if (status != DRAW_OK || queue->count != 1)
        return 0;
    return queue->entries[0].mesh.vao;
}

static void test_queue_presets(test_queue_fixture_t *fixture)
{
    assert(fixture != NULL);
    if (!test_queue_reset(fixture))
        return;
    scene_t *scene = &fixture->scene;
    if (!test_check(test_queue_item(scene, 2, 1, SCENE_OPAQUE), "quality fixture"))
        return;
    draw_view_t view = test_queue_view();
    scene_detail_t capped = TEST_QUEUE_LEVELS;
    test_check(scene_set_detail(scene, 0, &TEST_QUEUE_LEVELS) == SCENE_OK, "uncapped profile");
    test_check(test_queue_mesh(fixture, view, 2) == UINT32_MAX, "uncapped selects the base");
    test_check(test_queue_mesh(fixture, view, 8) == 7, "receding selects middle detail");
    test_check(test_queue_mesh(fixture, view, 8) == 7, "same input selects the same mesh");
    capped.finest = 1;
    capped.levels[1].below_px = 15;
    test_check(scene_set_detail(scene, 0, &capped) == SCENE_OK, "capped profile");
    test_check(test_queue_mesh(fixture, view, 2) == 7, "finest cap applies close up");
    test_check(test_queue_mesh(fixture, view, 8) == 8, "lower preset switches sooner");
    view.height_px *= 2;
    test_check(test_queue_mesh(fixture, view, 8) == 7, "uses actual target height");
    scene_detail_t lifted = capped;
    lifted.finest = 0;
    test_check(scene_set_detail(scene, 0, &lifted) == SCENE_OK, "remove cap");
    test_check(test_queue_mesh(fixture, view, 8) == UINT32_MAX, "lifting the cap resets history");
    capped.finest = 3;
    test_check(scene_set_detail(scene, 0, &capped) == SCENE_ERR_ARG, "cap beyond final level");
    test_check(scene_set_detail(scene, 0, NULL) == SCENE_OK, "return to a single mesh");
    test_check(test_queue_mesh(fixture, view, 20) == UINT32_MAX, "single mesh stays available");
}
