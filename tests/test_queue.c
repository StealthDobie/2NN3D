/* test_queue.c: the sort, culls and persistent LOD selection require no GL context. */

#include <math.h>

#include "nn3d/draw_queue.h"
#include "test.h"

/* Supplies a camera with a focal length of 100 drawable pixels. */
static draw_view_t test_queue_view(void);

/* Adds an origin-centred test sphere at the specified positive camera depth. */
static bool test_queue_item(scene_t *scene, float depth, uint32_t texture, scene_blend_t blend);

/* Checks full-width object names, stable ties and the separate transparent key order. */
static void test_queue_sort(void);

/* Checks screen radius, distance, all detail levels, oscillation and node reuse. */
static void test_queue_detail(void);

/* Tests the intersection of the colour and shadow lists. */
static void test_queue_shadows(void);

void test_queue_run(void)
{
    test_queue_sort();
    test_queue_detail();
    test_queue_shadows();
}

static draw_view_t test_queue_view(void)
{
    draw_view_t view = {.view = mat_identity(), .height_px = 200, .program = UINT32_MAX};
    mat_perspective_t lens = {1.57079633f, 1, 0.1f, 100};
    test_check(mat_perspective(&view.projection, lens) == MAT_OK, "queue projection");
    return view;
}

static bool test_queue_item(scene_t *scene, float depth, uint32_t texture, scene_blend_t blend)
{
    mesh_t mesh = {.vao = UINT32_MAX, .index_count = 6, .radius_m = 1};
    scene_material_t material = {.blend = blend, .opacity = 0.5f};
    size_t node = NN_NONE;
    return test_add_root(scene, &node, vec_make(0, 0, -depth)) &&
           scene_set_drawable(scene, node, mesh, (texture_t){.id = texture}) == SCENE_OK &&
           scene_set_material(scene, node, material) == SCENE_OK;
}

static void test_queue_sort(void)
{
    static scene_t scene;
    static draw_queue_t queue;
    if (!test_check(scene_init(&scene) == SCENE_OK &&
                    test_queue_item(&scene, 2, 1, SCENE_BLENDED) &&
                    test_queue_item(&scene, 9, UINT32_MAX, SCENE_OPAQUE) &&
                    test_queue_item(&scene, 3, 1, SCENE_CUTOUT) &&
                    test_queue_item(&scene, 6, UINT32_MAX, SCENE_BLENDED) &&
                    test_queue_item(&scene, 5, UINT32_MAX, SCENE_OPAQUE) &&
                    test_queue_item(&scene, 5, UINT32_MAX, SCENE_OPAQUE), "sort setup"))
        return;
    scene_update(&scene);
    if (!test_check(draw_collect(&queue, &scene, test_queue_view()) && queue.count == 6,
                    "collect opaque and blended objects"))
        return;
    const size_t expected[] = {2, 4, 5, 1, 3, 0};
    for (size_t i = 0; i < queue.count; i++)
        test_check(queue.entries[i].node == expected[i], "state, stable ties and depth order");
    test_check(queue.entries[1].key.texture_mesh == UINT64_MAX &&
               queue.entries[1].key.layer_program == UINT32_MAX, "preserve full object names");
}

static void test_queue_detail(void)
{
    static scene_t scene;
    static draw_queue_t queue;
    draw_view_t view = test_queue_view();
    scene_init(&scene);
    scene_detail_t detail = {
        .count = 2,
        .levels = {{{.vao = 7, .index_count = 6, .radius_m = 1}, 20},
                   {{.vao = 8, .index_count = 3, .radius_m = 1}, 10}}
    };
    if (!test_check(test_queue_item(&scene, 10, 1, SCENE_OPAQUE) &&
                    scene_set_detail(&scene, 0, &detail) == SCENE_OK, "detail setup"))
        return;
    scene_update(&scene);
    test_check(draw_level(&detail, SCENE_MAX_LODS, 9.9f) == 2 &&
               draw_level(&detail, 2, 24) == 0 && draw_level(&detail, 0, 9) == 2,
               "select fresh and skip across two thresholds");
    size_t fine = 1, coarse = 2;
    for (size_t i = 0; i < 100; i++) {
        float radius = i % 2 ? 10.1f : 9.9f;
        fine = draw_level(&detail, fine, radius);
        coarse = draw_level(&detail, coarse, radius);
        test_check(fine == 1 && coarse == 2, "one percent noise cannot switch either side");
    }
    float radius = draw_radius_px(vec_make(0, 0, -10), 1, 100);
    test_check(fabsf(radius - 100 / sqrtf(99)) < 1e-5f &&
               draw_radius_px(vec_make(6, 0, -10), 1, 100) > radius &&
               isinf(draw_radius_px(vec_make(0, 0, -1), 1, 100)),
               "perspective projection accounts for off-axis and near-eye spheres");
    scene_detail_t limits = detail;
    limits.min_radius_px = 11;
    test_check(scene_set_detail(&scene, 0, &limits) == SCENE_OK &&
               draw_collect(&queue, &scene, view) && queue.count == 0, "small sphere culled");
    scene_set_scale(&scene, 0, vec_make(2, 1, 1));
    scene_update(&scene);
    test_check(draw_collect(&queue, &scene, view) && queue.count == 1 &&
               queue.entries[0].mesh.vao == UINT32_MAX, "nonuniform scale keeps the sphere");
    scene_detail_t distant = {.max_distance_m = 9};
    test_check(scene_set_detail(&scene, 0, &distant) == SCENE_OK &&
               draw_collect(&queue, &scene, view) && queue.count == 0, "distance cull");
    scene_set_detail(&scene, 0, &detail);
    scene_set_scale(&scene, 0, vec_make(1, 1, 1));
    scene_set_position(&scene, 0, vec_make(0, 0, -12));
    scene_update(&scene);
    test_check(draw_collect(&queue, &scene, view) && queue.entries[0].mesh.vao == 8,
               "first occupant switches to coarse detail");
    scene_remove(&scene, 0);
    test_check(test_queue_item(&scene, 10, 1, SCENE_OPAQUE) &&
               scene.nodes[0].detail == NULL && scene_set_detail(&scene, 0, &detail) == SCENE_OK,
               "reuse clears borrowed detail");
    scene_update(&scene);
    test_check(draw_collect(&queue, &scene, view) && queue.entries[0].mesh.vao == 7,
               "replacement ignores previous generation's hysteresis");
    /* The same node can swap immutable descriptors without changing its base VAO.
     * The new threshold lies in the old dead band. Start from its nominal level. */
    scene_detail_t replacement = detail;
    replacement.levels[1].below_px = 10.2f;
    test_check(scene_set_detail(&scene, 0, &replacement) == SCENE_OK &&
               draw_collect(&queue, &scene, view) && queue.count == 1 &&
               queue.entries[0].mesh.vao == 8, "new thresholds discard old hysteresis");
    test_check(scene_set_detail(&scene, 0, &detail) == SCENE_OK &&
               draw_collect(&queue, &scene, view) && queue.count == 1 &&
               queue.entries[0].mesh.vao == 7, "restored thresholds select nominal level");
    scene_detail_t bad = detail;
    bad.levels[1].below_px = 21;
    test_check(scene_set_detail(&scene, 0, &bad) == SCENE_ERR_ARG &&
               scene.nodes[0].detail == &detail, "reject unordered detail thresholds");
    scene_material_t invalid = {.blend = SCENE_BLENDED, .opacity = NAN};
    test_check(scene_set_material(&scene, 0, invalid) == SCENE_ERR_ARG, "reject NaN opacity");
}

static void test_queue_shadows(void)
{
    static scene_t scene;
    static draw_queue_t queue;
    draw_view_t view = test_queue_view();
    scene_init(&scene);
    if (!test_check(test_queue_item(&scene, 3, 1, SCENE_BLENDED) &&
                    test_queue_item(&scene, 4, 1, SCENE_CUTOUT) &&
                    test_queue_item(&scene, 5, 1, SCENE_OPAQUE), "caster setup"))
        return;
    scene_set_position(&scene, 1, vec_make(99, 0, -4));
    scene_set_material(&scene, 2, (scene_material_t){.no_shadow = true});
    scene_update(&scene);
    test_check(draw_collect(&queue, &scene, view) && queue.count == 2,
               "no shadow pass skips off-camera entries");
    view.shadows = true;
    test_check(draw_collect(&queue, &scene, view) && queue.count == 3 &&
               queue.entries[0].caster && !queue.entries[0].visible &&
               !queue.entries[1].caster && !queue.entries[2].caster,
               "keep off-camera cutouts and filter transparent or opted-out casters");
}
