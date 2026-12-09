/* test_scene.c: parent-before-child world matrices and scene error paths. */

#include "test.h"

/* A child's world position is its parent's plus its own offset. */
static void test_scene_parenting(void);

/* Bad arguments and bad links are reported, not applied. */
static void test_scene_errors(void);

/* The graph refuses a node past its capacity. */
static void test_scene_capacity(void);

void test_scene_run(void)
{
    test_scene_parenting();
    test_scene_errors();
    test_scene_capacity();
}

static void test_scene_parenting(void)
{
    scene_t scene;
    size_t root = 0;
    size_t child = 0;
    vec3_t world = vec_zero();

    if (!test_check(scene_init(&scene) == SCENE_OK, "scene init"))
        return;
    if (!test_check(test_add_root(&scene, &root, vec_make(1.0f, 2.0f, 3.0f)), "scene root"))
        return;
    if (!test_check(scene_add(&scene, &child, root) == SCENE_OK, "scene child"))
        return;
    test_check(scene_set_position(&scene, child, vec_make(4.0f, 0.0f, 0.0f)) == SCENE_OK,
               "child position");
    scene_update(&scene);
    test_check(scene_world_position(&scene, &world, child) == SCENE_OK, "child world");
    test_check(test_near_vec(world, vec_make(5.0f, 2.0f, 3.0f)), "child inherits parent");
}

static void test_scene_errors(void)
{
    scene_t scene;
    size_t first = 0;
    size_t second = 0;
    vec3_t out = vec_zero();

    if (!test_check(scene_init(&scene) == SCENE_OK, "scene init"))
        return;
    test_check(scene_init(NULL) == SCENE_ERR_ARG, "init null");
    test_check(scene_add(&scene, NULL, NN_NONE) == SCENE_ERR_ARG, "add null out");
    test_check(scene_add(&scene, &first, 0) == SCENE_ERR_PARENT, "parent must already exist");
    if (!test_check(scene_add(&scene, &first, NN_NONE) == SCENE_OK, "add first"))
        return;
    if (!test_check(scene_add(&scene, &second, NN_NONE) == SCENE_OK, "add second"))
        return;
    scene_material_t material = { .tint = {1, 0, 0}, .fog_per_m = 1 };
    test_check(scene_set_material(&scene, second, material) == SCENE_OK, "set material");
    test_check(scene.nodes[first].material.fog_per_m == 0, "neighbor keeps default material");
    material.fog_per_m = -1;
    test_check(scene_set_material(&scene, second, material) == SCENE_ERR_ARG, "reject negative fog");
    test_check(scene_set_parent(&scene, first, second) == SCENE_ERR_PARENT,
               "parent index must be lower");
    test_check(scene_set_position(&scene, scene.count, vec_zero()) == SCENE_ERR_BOUNDS,
               "position out of bounds");
    test_check(scene_position(&scene, NULL, first) == SCENE_ERR_ARG, "position null out");
    test_check(scene_world_position(NULL, &out, first) == SCENE_ERR_ARG, "world null scene");
}

static void test_scene_capacity(void)
{
    scene_t scene;
    size_t node = 0;
    size_t added = 0;

    if (!test_check(scene_init(&scene) == SCENE_OK, "scene init"))
        return;
    for (size_t idx = 0; idx < (size_t)SCENE_MAX_NODES; idx++) {
        if (scene_add(&scene, &node, NN_NONE) == SCENE_OK)
            added += 1;
    }
    test_check(added == (size_t)SCENE_MAX_NODES, "scene fills to capacity");
    test_check(scene_add(&scene, &node, NN_NONE) == SCENE_ERR_FULL, "scene full");
}
