/* Owns the optional Neon Switchback manifest and borrowed scene model resources. */

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "neon.h"
#include "nn3d/gltf_gpu.h"
#include "nn3d/host.h"
#include "nn3d/path.h"

static const float NEON_ARRIVAL_END_M = 10;
static const float NEON_TERMINAL_START_M = -11;

/* Read the reflection cube in OpenGL face order. */
static bool neon_load_reflection(neon_t *route);

/* Start a model upload in an empty game-owned slot. */
static bool neon_load_model(neon_model_t *model, const char *root, const char *name);

/* Return a ready model borrowed by the scene or a zero result on failure. */
static world_model_t neon_resolve(void *user, const char *name);

bool neon_init(neon_t *route, const char *asset_root)
{
    if (!route || !asset_root || route->world)
        return false;
    char path[PATH_BYTES] = {0};
    if (path_join(path, sizeof(path), asset_root, "neon/world.json") != PATH_OK)
        return false;
    char *bytes = malloc(WORLD_JSON_BYTES);
    world_t *world = malloc(sizeof(*world));
    size_t length = 0;
    world_error_t error = {0};
    bool ready = bytes && world && host_read_file(bytes, &length, WORLD_JSON_BYTES, path)
        == HOST_OK && world_read(world, &error, bytes, length) == WORLD_OK;
    free(bytes);
    if (!ready) {
        fprintf(stderr, "%s:%zu: %s\n", path, error.offset,
                error.message ? error.message : "unable to read world");
        free(world);
        return false;
    }
    route->asset_root = asset_root;
    route->world = world;
    if (neon_load_model(&route->car, asset_root, "neon/hero.glb") &&
        neon_load_reflection(route))
        return true;
    fprintf(stderr, "neon: unable to load the hero model or reflection probe\n");
    neon_deinit(route);
    return false;
}

bool neon_place(neon_t *route, scene_t *scene)
{
    if (!route || !route->world || !scene)
        return false;
    world_error_t error = {0};
    world_assets_t models = {.resolve = neon_resolve, .user = route};
    if (world_place(scene, route->world, models, &error) == WORLD_OK)
        return true;
    fprintf(stderr, "neon object %zu: %s\n", error.object,
            error.message ? error.message : "unable to place model");
    return false;
}

bool neon_place_car(neon_t *route, scene_t *scene, size_t parent)
{
    if (!route || !route->car.asset || !route->car.gpu || !scene)
        return false;
    size_t needed = 0;
    gltf_placement_t placement = {.parent = parent, .gpu = route->car.gpu};
    return gltf_scene_add(scene, &needed, route->car.asset, placement) == GLTF_OK;
}

void neon_deinit(neon_t *route)
{
    if (!route)
        return;
    for (size_t i = 0; i < NEON_MODELS; ++i) {
        gltf_gpu_destroy(route->models[i].gpu);
        gltf_asset_destroy(route->models[i].asset);
    }
    skybox_deinit(&route->reflection);
    gltf_gpu_destroy(route->car.gpu);
    gltf_asset_destroy(route->car.asset);
    free(route->world);
    *route = (neon_t){0};
}

const char *neon_sector(float z_m)
{
    if (z_m > NEON_ARRIVAL_END_M)
        return "ARRIVAL";
    if (z_m > NEON_TERMINAL_START_M)
        return "RELAY";
    return "TERMINAL";
}

static bool neon_load_reflection(neon_t *route)
{
    static const char *const tails[TEXTURE_CUBE_FACES] = {
        "neon/reflection-px.jpg", "neon/reflection-nx.jpg",
        "neon/reflection-py.jpg", "neon/reflection-ny.jpg",
        "neon/reflection-pz.jpg", "neon/reflection-nz.jpg"
    };
    char storage[TEXTURE_CUBE_FACES][PATH_BYTES];
    const char *paths[TEXTURE_CUBE_FACES];
    for (size_t i = 0; i < TEXTURE_CUBE_FACES; ++i) {
        if (path_join(storage[i], sizeof(storage[i]), route->asset_root, tails[i]) != PATH_OK)
            return false;
        paths[i] = storage[i];
    }
    return skybox_load(&route->reflection, paths) == SKYBOX_OK;
}

static bool neon_load_model(neon_model_t *model, const char *root, const char *name)
{
    assert(model && root && name && !model->asset && !model->gpu);
    char path[PATH_BYTES] = {0};
    if (path_join(path, sizeof(path), root, name) != PATH_OK)
        return false;
    if (gltf_asset_create(&model->asset, path) != GLTF_OK)
        return false;
    if (gltf_gpu_create(&model->gpu, model->asset) != GLTF_OK) {
        gltf_asset_destroy(model->asset);
        model->asset = NULL;
        return false;
    }
    memcpy(model->name, name, strlen(name) + 1);
    return true;
}

static world_model_t neon_resolve(void *user, const char *name)
{
    neon_t *route = user;
    assert(route && route->asset_root && name);
    neon_model_t *slot = NULL;
    for (size_t i = 0; i < NEON_MODELS; ++i) {
        neon_model_t *model = &route->models[i];
        if (!slot && !model->asset)
            slot = model;
        if (model->asset && strcmp(model->name, name) == 0)
            return (world_model_t){.asset = model->asset, .gpu = model->gpu};
    }
    if (!slot || !neon_load_model(slot, route->asset_root, name))
        return (world_model_t){0};
    return (world_model_t){.asset = slot->asset, .gpu = slot->gpu};
}
