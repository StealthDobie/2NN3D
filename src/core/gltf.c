/* Owns the translation from a temporary cgltf document to engine storage. */

#include <assert.h>
#include <stdlib.h>

#include "gltf_import.h"
#include "stb_image.h"

typedef struct {
    const char *path;
    const uint8_t *bytes;
    size_t size;
} gltf_source_t;

/* Deviation: cgltf's allocator callbacks take an untyped context. Charge all parser
 * allocations, including temporary tokens, to one budget for the duration of a load. */
static void *gltf_allocate(void *context, cgltf_size size);

/* Releases one cgltf allocation. The budget counts cumulative work. */
static void gltf_release(void *context, void *memory);

static const cgltf_memory_options GLTF_MEMORY = {
    .alloc_func = gltf_allocate, .free_func = gltf_release
};

/* Publishes an asset only once the temporary document has been translated in full. */
static gltf_status_t gltf_load(gltf_asset_t **out, gltf_source_t source);

/* Translates cgltf's parse result into the loader's status vocabulary. */
static gltf_status_t gltf_parse(cgltf_data **out, gltf_source_t source, size_t *remaining);

/* Fills a zeroed asset. The caller destroys partial results on failure. */
static gltf_status_t gltf_import(gltf_asset_t *asset, cgltf_data *data, const char *path);

gltf_status_t gltf_asset_create(gltf_asset_t **out, const char *path)
{
    return gltf_load(out, (gltf_source_t){ .path = path });
}

gltf_status_t gltf_asset_create_memory(gltf_asset_t **out, const uint8_t *bytes, size_t size)
{
    return gltf_load(out, (gltf_source_t){ .bytes = bytes, .size = size });
}

gltf_info_t gltf_asset_info(const gltf_asset_t *asset)
{
    return asset ? asset->info : (gltf_info_t){0};
}

const gltf_mesh_t *gltf_asset_mesh(const gltf_asset_t *asset, size_t index)
{
    if (!asset || index >= asset->info.meshes)
        return NULL;
    return &asset->meshes[index];
}

void gltf_asset_destroy(gltf_asset_t *asset)
{
    if (!asset)
        return;
    for (size_t i = 0; i < asset->info.meshes; i++) {
        mesh_cpu_deinit(&asset->meshes[i].cpu);
        free(asset->meshes[i].tangents);
    }
    for (size_t i = 0; i < asset->info.images; i++)
        stbi_image_free(asset->images[i].pixels);
    free(asset->images);
    free(asset->meshes);
    free(asset->nodes);
    free(asset);
}

static void *gltf_allocate(void *context, cgltf_size size)
{
    assert(context != NULL);
    size_t *remaining = context;
    if (size > *remaining)
        return NULL;
    *remaining -= size;
    return malloc(size ? size : 1);
}

static void gltf_release(void *context, void *memory)
{
    (void)context;
    free(memory);
}

static gltf_status_t gltf_load(gltf_asset_t **out, gltf_source_t source)
{
    if (!out)
        return GLTF_ERR_ARG;
    *out = NULL;
    if (!source.path && !source.bytes)
        return GLTF_ERR_ARG;
    if (source.size > GLTF_MAX_BYTES)
        return GLTF_ERR_LIMIT;
    size_t remaining = GLTF_MAX_BYTES;
    cgltf_data *data = NULL;
    gltf_status_t status = gltf_parse(&data, source, &remaining);
    if (status != GLTF_OK)
        return status;
    gltf_asset_t *asset = calloc(1, sizeof(*asset));
    status = asset ? gltf_import(asset, data, source.path) : GLTF_ERR_ALLOC;
    cgltf_free(data);
    if (status == GLTF_OK)
        *out = asset;
    else
        gltf_asset_destroy(asset);
    return status;
}

static gltf_status_t gltf_parse(cgltf_data **out, gltf_source_t source, size_t *remaining)
{
    assert(out && remaining);
    cgltf_options options = { .memory = GLTF_MEMORY };
    options.memory.user_data = remaining;
    cgltf_result result = source.path ? cgltf_parse_file(&options, source.path, out) :
                          cgltf_parse(&options, source.bytes, source.size, out);
    if (result == cgltf_result_file_not_found || result == cgltf_result_io_error)
        return GLTF_ERR_FILE;
    if (result == cgltf_result_out_of_memory)
        return GLTF_ERR_ALLOC;
    return result == cgltf_result_success ? GLTF_OK : GLTF_ERR_FORMAT;
}

static gltf_status_t gltf_import(gltf_asset_t *asset, cgltf_data *data, const char *path)
{
    assert(asset && data);
    GLTF_TRY(gltf_validate(data));
    cgltf_options options = { .memory = data->memory };
    cgltf_result result = cgltf_load_buffers(&options, data, path);
    if (result == cgltf_result_out_of_memory)
        return GLTF_ERR_ALLOC;
    if (result != cgltf_result_success)
        return GLTF_ERR_FILE;
    for (size_t i = 0; i < data->buffers_count; i++) {
        if (!data->buffers[i].data)
            return GLTF_ERR_FILE;
    }
    asset->info.materials = data->materials_count;
    GLTF_TRY(gltf_read_nodes(asset, data));
    GLTF_TRY(gltf_read_meshes(asset, data));
    return gltf_read_images(asset, data, path);
}
