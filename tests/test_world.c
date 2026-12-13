/* The versioned scene format must parse strictly and append placements atomically. */
#include <stdlib.h>
#include <string.h>

#include "nn3d/world.h"
#include "test.h"

static const char WORLD_FIXTURE[] = NN3D_TEST_ROOT "/assets/gltf/block.glb";
static const char WORLD_VALID[] =
    "{\"objects\":[{\"position\":[1e1,-0.25,0],\"model\":\"block.glb\"},"
    "{\"rotation\":[0,0,0,2],\"model\":\"block.glb\",\"position\":[0,0,4],"
    "\"scale\":[2,3,4]}],\"version\":1}";

/* Compare a rejected document against the retained valid placements. */
static void world_check_invalid(world_t *world);
/* Exercise static model reuse, final transforms and scene rollback. */
static void world_check_placement(world_t *world);
/* Return the borrowed block fixture when its key matches. */
static world_model_t world_test_resolve(void *asset, const char *relative_path);

void test_world_run(void)
{
    world_t *world = calloc(1, sizeof(*world));
    if (!test_check(world != NULL, "world fixture allocation"))
        return;
    world_status_t status = world_read(world, NULL, WORLD_VALID, sizeof(WORLD_VALID) - 1);
    if (test_check(status == WORLD_OK && world->count == 2, "unordered world fields parse")) {
        test_check(test_near_vec(world->objects[0].position, vec_make(10, -0.25f, 0)),
                   "signed and exponent positions");
        test_check(test_near_vec(world->objects[0].scale, vec_make(1, 1, 1)), "default scale");
        test_check(test_near(world->objects[1].rotation.w, 1), "normalizes quaternion");
        world_check_invalid(world);
        world_check_placement(world);
    }
    free(world);
}

static void world_check_invalid(world_t *world)
{
    static const struct {
        const char *json;
        world_status_t status;
        size_t object;
    } cases[] = {
        {"{\"version\":2,\"objects\":[]}", WORLD_ERR_VERSION, SIZE_MAX},
        {"{\"version\":1.00000001,\"objects\":[]}", WORLD_ERR_JSON, SIZE_MAX},
        {"{\"version\":1,\"version\":1,\"objects\":[]}", WORLD_ERR_FIELD, SIZE_MAX},
        {"{\"version\":1,\"objects\":[]}{}", WORLD_ERR_JSON, SIZE_MAX},
        {"{\"version\":1,\"objects\":[{\"model\":\"../a.glb\"}]}", WORLD_ERR_PATH, 0},
        {"{\"version\":1,\"objects\":[{\"model\":\"a.glb\",\"position\":[1,2]}]}",
         WORLD_ERR_TRANSFORM, 0},
        {"{\"version\":1,\"objects\":[{\"model\":\"a.glb\",\"position\":[1e999,2,3]}]}",
         WORLD_ERR_TRANSFORM, 0},
        {"{\"version\":1,\"objects\":[{\"model\":\"a.glb\",\"position\":[01,2,3]}]}",
         WORLD_ERR_TRANSFORM, 0},
        {"{\"version\":1,\"objects\":[{\"model\":\"a.glb\",\"position\":[0,0,0],"
         "\"rotation\":[0,0,0,0]}]}", WORLD_ERR_TRANSFORM, 0}
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        world_error_t error = {0};
        const char *json = cases[i].json;
        world_status_t status = world_read(world, &error, json, strlen(json));
        test_check(status == cases[i].status && error.object == cases[i].object &&
                   error.message && error.offset < strlen(json), "bounded world error");
        test_check(world->count == 2 && world->objects[0].position.x == 10,
                   "bad world leaves result unchanged");
    }
}

static void world_check_placement(world_t *world)
{
    scene_t *scene = malloc(sizeof(*scene));
    if (!test_check(scene != NULL, "world scene allocation"))
        return;
    gltf_asset_t *asset = NULL;
    if (!test_check(gltf_asset_create(&asset, WORLD_FIXTURE) == GLTF_OK, "world model fixture")) {
        free(scene);
        return;
    }
    world_assets_t assets = {.resolve = world_test_resolve, .user = asset};
    (void)scene_init(scene);
    world_error_t error = {0};
    char original[WORLD_PATH_BYTES];
    memcpy(original, world->objects[1].model, sizeof(original));
    memcpy(world->objects[1].model, "missing.glb", sizeof("missing.glb"));
    world_status_t status = world_place(scene, world, assets, &error);
    test_check(status == WORLD_ERR_ASSET && error.object == 1 && scene->count == 0,
               "second missing asset rolls back the entire placement");
    memcpy(world->objects[1].model, original, sizeof(original));
    status = world_place(scene, world, assets, &error);
    if (test_check(status == WORLD_OK && scene->count == 4, "world appends two model instances")) {
        scene_update(scene);
        test_check(test_near_vec(mat_translation(scene->nodes[1].world), vec_make(10, -0.25f, 0)),
                   "first model inherits placement position");
        test_check(test_near_vec(mat_translation(scene->nodes[3].world), vec_make(0, 0, 4)) &&
                   test_near_vec(scene->nodes[2].scale, vec_make(2, 3, 4)),
                   "second model has its own transform");
    }
    gltf_asset_destroy(asset);
    free(scene);
}

static world_model_t world_test_resolve(void *asset, const char *relative_path)
{
    return (world_model_t){.asset = strcmp(relative_path, "block.glb") == 0 ? asset : NULL};
}
