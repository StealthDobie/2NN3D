/* Decode glTF images once, in the top-left order used by TEXCOORD_0. */

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#include "gltf_import.h"
#include "nn3d/path.h"
#include "stb_image.h"

enum { GLTF_MAX_IMAGE_PX = 4096, GLTF_BASE64_GROUP = 4, GLTF_BASE64_BYTES = 3 };
static const char GLTF_DATA[] = "data:";
static const char GLTF_BASE64[] = ";base64,";

/* Resolves a buffer view, an embedded data URI or a local image file. */
static gltf_status_t gltf_read_image(gltf_image_t *out, size_t *remaining,
                                     const cgltf_image *image, const char *path);

/* Resolves the percent-encoded file name relative to the document. */
static gltf_status_t gltf_resolve_image_path(char *out, size_t capacity,
                                             const char *path, const char *uri);

/* Decodes a self-contained PNG or JPEG data URI. */
static gltf_status_t gltf_decode_image_uri(gltf_image_t *out, size_t *remaining,
                                           const char *uri);

/* Checks dimensions against the pixel budget before committing a decoded image. */
static gltf_status_t gltf_decode_image(gltf_image_t *out, size_t *remaining,
                                       gltf_source_t source);

/* Reads the dimensions from the image header without decoding pixels. */
static gltf_status_t gltf_read_image_size(gltf_image_t *out, gltf_source_t source);

/* Loads top-row-first RGBA pixels at the dimensions approved by the caller. */
static gltf_status_t gltf_load_image_pixels(gltf_image_t *out, gltf_source_t source);

gltf_status_t gltf_read_images(gltf_asset_t *asset, const cgltf_data *data,
                               const char *path, size_t remaining)
{
    assert(asset && data);
    if (!data->images_count)
        return GLTF_OK;
    asset->images = calloc(data->images_count, sizeof(*asset->images));
    if (!asset->images)
        return GLTF_ERR_ALLOC;
    asset->info.images = data->images_count;
    for (size_t i = 0; i < data->images_count; i++) {
        const cgltf_image *image = &data->images[i];
        gltf_status_t status = gltf_read_image(&asset->images[i], &remaining, image, path);
        if (status != GLTF_OK)
            return status;
    }
    return GLTF_OK;
}

static gltf_status_t gltf_read_image(gltf_image_t *out, size_t *remaining,
                                     const cgltf_image *image, const char *path)
{
    assert(out && remaining && image);
    if (image->buffer_view) {
        if (image->uri)
            return GLTF_ERR_FORMAT;
        gltf_source_t source = {
            .bytes = cgltf_buffer_view_data(image->buffer_view), .size = image->buffer_view->size
        };
        return gltf_decode_image(out, remaining, source);
    }
    const char *uri = image->uri;
    if (!uri || !*uri)
        return GLTF_ERR_FORMAT;
    if (strncmp(uri, GLTF_DATA, sizeof(GLTF_DATA) - 1) == 0)
        return gltf_decode_image_uri(out, remaining, uri);
    char file[PATH_BYTES] = {0};
    gltf_status_t status = gltf_resolve_image_path(file, sizeof(file), path, uri);
    if (status != GLTF_OK)
        return status;
    return gltf_decode_image(out, remaining, (gltf_source_t){ .path = file });
}

static gltf_status_t gltf_resolve_image_path(char *out, size_t capacity,
                                             const char *path, const char *uri)
{
    assert(out && uri);
    if (!path)
        return GLTF_ERR_FILE;
    if (strchr(uri, ':') || *uri == '/' || *uri == '\\')
        return GLTF_ERR_UNSUPPORTED;
    const char *slash = strrchr(path, '/');
    const char *back = strrchr(path, '\\');
    if (back && (!slash || back > slash))
        slash = back;
    size_t prefix = slash ? (size_t)(slash - path) + 1 : 0;
    size_t length = strlen(uri);
    if (prefix >= capacity || length >= capacity - prefix)
        return GLTF_ERR_LIMIT;
    memcpy(out, path, prefix);
    memcpy(out + prefix, uri, length + 1);
    cgltf_decode_uri(out + prefix);
    return GLTF_OK;
}

static gltf_status_t gltf_decode_image_uri(gltf_image_t *out, size_t *remaining,
                                           const char *uri)
{
    assert(out && remaining && uri);
    const char *marker = strstr(uri, GLTF_BASE64);
    if (!marker || strstr(uri, "image/ktx2"))
        return GLTF_ERR_UNSUPPORTED;
    const char *payload = marker + sizeof(GLTF_BASE64) - 1;
    size_t length = strlen(payload);
    if (!length || length % GLTF_BASE64_GROUP)
        return GLTF_ERR_FORMAT;
    size_t size = length / GLTF_BASE64_GROUP * GLTF_BASE64_BYTES;
    const char *last = payload + length - 1;
    size -= last[0] == '=';
    size -= last[-1] == '=';
    cgltf_options options = {0};
    void *bytes = NULL;
    cgltf_result result = cgltf_load_buffer_base64(&options, size, payload, &bytes);
    if (result != cgltf_result_success)
        return GLTF_ERR_IMAGE;
    gltf_source_t source = { .bytes = bytes, .size = size };
    gltf_status_t status = gltf_decode_image(out, remaining, source);
    free(bytes);
    return status;
}

static gltf_status_t gltf_decode_image(gltf_image_t *out, size_t *remaining,
                                       gltf_source_t source)
{
    assert(out && remaining && (source.path || source.bytes));
    gltf_status_t status = gltf_read_image_size(out, source);
    if (status != GLTF_OK)
        return status;
    if (out->width_px > GLTF_MAX_IMAGE_PX || out->height_px > GLTF_MAX_IMAGE_PX)
        return GLTF_ERR_LIMIT;
    size_t stride = (size_t)out->width_px * TEXTURE_CHANNELS;
    status = gltf_charge_bytes(remaining, (size_t)out->height_px, stride);
    if (status != GLTF_OK)
        return status;
    return gltf_load_image_pixels(out, source);
}

static gltf_status_t gltf_read_image_size(gltf_image_t *out, gltf_source_t source)
{
    assert(out && (source.path || source.bytes));
    int width = 0;
    int height = 0;
    int valid = 0;
    if (source.path)
        valid = stbi_info(source.path, &width, &height, NULL);
    else
        valid = stbi_info_from_memory(source.bytes, (int)source.size, &width, &height, NULL);
    if (!valid || width <= 0 || height <= 0)
        return GLTF_ERR_IMAGE;
    out->width_px = width;
    out->height_px = height;
    return GLTF_OK;
}

static gltf_status_t gltf_load_image_pixels(gltf_image_t *out, gltf_source_t source)
{
    assert(out && (source.path || source.bytes));
    assert(out->width_px > 0 && out->height_px > 0);
    int width = 0;
    int height = 0;
    int size = (int)source.size;
    stbi_set_flip_vertically_on_load(0);
    if (source.path)
        out->pixels = stbi_load(source.path, &width, &height, NULL, TEXTURE_CHANNELS);
    else
        out->pixels = stbi_load_from_memory(source.bytes, size, &width, &height, NULL,
                                            TEXTURE_CHANNELS);
    if (!out->pixels || width != out->width_px || height != out->height_px)
        return GLTF_ERR_IMAGE;
    return GLTF_OK;
}
