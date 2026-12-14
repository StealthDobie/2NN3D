/* WebAssembly adapter for the Cybertruck clock, tyre contact patch and static props. */

#include <assert.h>
#include <emscripten/emscripten.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>

#include "nn3d/gltf.h"
#include "nn3d/terrain.h"
#include "nn3d/timestep.h"

enum {
    RANGE_HZ = 120,
    RANGE_MAX_STEPS = 16,
    RANGE_GRID = 17,
    RANGE_VERTEX_FLOATS = 12
};

_Static_assert(sizeof(mesh_vertex_t) == RANGE_VERTEX_FLOATS * sizeof(float),
               "Browser interleaved vertex stride changed");

typedef struct {
    terrain_t patch;
    timestep_t clock;
} range_t;

/* Borrowed views into a single primitive until the browser releases its asset. */
typedef struct {
    gltf_asset_t *asset;
    const mesh_vertex_t *vertices;
    size_t vertex_count;
    const uint32_t *indices;
    size_t index_count;
    const uint8_t *rgba;
    int32_t width;
    int32_t height;
} range_prop_t;

/* Fill the required output with borrowed buffers from one live textured prop. */
static gltf_status_t range_bind_prop(range_prop_t *out, gltf_asset_t *asset);

/* Wasm exports use pointer handles. A null result signals failed initialization. */
EMSCRIPTEN_KEEPALIVE range_t *range_create(void)
{
    range_t *range = calloc(1, sizeof(*range));
    if (!range)
        return NULL;
    timestep_cfg_t cfg = {
        .step_s = 1.0f / (float)RANGE_HZ,
        .max_frame_s = (float)RANGE_MAX_STEPS / (float)RANGE_HZ,
        .max_steps = RANGE_MAX_STEPS
    };
    if (timestep_init(&range->clock, cfg) != TIMESTEP_OK ||
        terrain_init_flat(&range->patch, RANGE_GRID, 1, 0) != TERRAIN_OK) {
        free(range);
        return NULL;
    }
    return range;
}

EMSCRIPTEN_KEEPALIVE void range_destroy(range_t *range)
{
    if (!range)
        return;
    terrain_deinit(&range->patch);
    free(range);
}

EMSCRIPTEN_KEEPALIVE float *range_samples(range_t *range)
{
    return range ? range->patch.height_m : NULL;
}

EMSCRIPTEN_KEEPALIVE size_t range_grid(const range_t *range)
{
    return range ? range->patch.grid : 0;
}

EMSCRIPTEN_KEEPALIVE float range_spacing(const range_t *range)
{
    return range ? range->patch.cell_m : 0;
}

/* The JS simulation needs a scalar height. NaN is reserved for invalid coordinates. */
EMSCRIPTEN_KEEPALIVE float range_height(const range_t *range, float x, float z)
{
    float height = 0;
    if (!range || terrain_surface_height(&range->patch, &height, x, z) != TERRAIN_OK)
        return NAN;
    return height;
}

/* Return the step count directly to JS. Negative values encode clock errors. */
EMSCRIPTEN_KEEPALIVE int32_t range_advance(range_t *range, float seconds)
{
    size_t steps = 0;
    if (!range || timestep_advance(&range->clock, &steps, seconds) != TIMESTEP_OK)
        return TIMESTEP_ERR_ARG;
    return (int32_t)steps;
}

EMSCRIPTEN_KEEPALIVE float range_alpha(const range_t *range)
{
    return range ? timestep_alpha(&range->clock) : 0;
}

/* Return NULL for an invalid or untextured prop. JS copies the buffers before destruction. */
EMSCRIPTEN_KEEPALIVE range_prop_t *range_prop_create(const uint8_t *bytes, size_t size)
{
    gltf_asset_t *asset = NULL;
    if (gltf_asset_create_memory(&asset, bytes, size) != GLTF_OK)
        return NULL;
    range_prop_t *prop = calloc(1, sizeof(*prop));
    if (!prop || range_bind_prop(prop, asset) != GLTF_OK) {
        free(prop);
        gltf_asset_destroy(asset);
        return NULL;
    }
    return prop;
}

EMSCRIPTEN_KEEPALIVE void range_prop_destroy(range_prop_t *prop)
{
    if (!prop)
        return;
    gltf_asset_destroy(prop->asset);
    free(prop);
}

static gltf_status_t range_bind_prop(range_prop_t *out, gltf_asset_t *asset)
{
    assert(out && asset);
    if (gltf_asset_info(asset).meshes != 1)
        return GLTF_ERR_UNSUPPORTED;
    const gltf_mesh_t *mesh = gltf_asset_mesh(asset, 0);
    if (!mesh)
        return GLTF_ERR_FORMAT;
    const gltf_image_t *image = gltf_asset_image(asset, mesh->maps[GLTF_MAP_BASE_COLOR].image);
    if (!image)
        return GLTF_ERR_IMAGE;
    *out = (range_prop_t){
        .asset = asset, .vertices = mesh->cpu.vertices, .vertex_count = mesh->cpu.vertex_count,
        .indices = mesh->cpu.indices, .index_count = mesh->cpu.index_count,
        .rgba = image->pixels, .width = image->width_px, .height = image->height_px
    };
    return GLTF_OK;
}
