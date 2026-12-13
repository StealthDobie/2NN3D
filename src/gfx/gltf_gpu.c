/* Owns uploaded glTF meshes and textures, shared by every placement. */

#include <assert.h>
#include <stdlib.h>

#include "nn3d/gltf_gpu.h"
#include "nn3d/mesh_gpu.h"
#include "../gltf_gpu_internal.h"

static const uint8_t GLTF_WHITE[] = {255, 255, 255, 255};

/* Uploads each unique image once. The caller releases partial uploads. */
static gltf_status_t gltf_upload_images(gltf_gpu_t *gpu);

/* Uploads each primitive once, sharing a white texel for factor-only materials. */
static gltf_status_t gltf_upload_meshes(gltf_gpu_t *gpu);

gltf_status_t gltf_gpu_create(gltf_gpu_t **out, const gltf_asset_t *asset)
{
    if (!out)
        return GLTF_ERR_ARG;
    *out = NULL;
    if (!asset)
        return GLTF_ERR_ARG;
    gltf_gpu_t *gpu = calloc(1, sizeof(*gpu));
    if (!gpu)
        return GLTF_ERR_ALLOC;
    gpu->asset = asset;
    gltf_status_t status = gltf_upload_images(gpu);
    if (status == GLTF_OK)
        status = gltf_upload_meshes(gpu);
    if (status != GLTF_OK) {
        gltf_gpu_destroy(gpu);
        return status;
    }
    *out = gpu;
    return GLTF_OK;
}

void gltf_gpu_destroy(gltf_gpu_t *gpu)
{
    if (!gpu)
        return;
    gltf_info_t info = gltf_asset_info(gpu->asset);
    if (gpu->meshes) {
        for (size_t i = 0; i < info.meshes; i++)
            mesh_deinit(&gpu->meshes[i]);
    }
    if (gpu->images) {
        for (size_t i = 0; i < info.images; i++)
            texture_deinit(&gpu->images[i]);
    }
    texture_deinit(&gpu->white);
    free(gpu->meshes);
    free(gpu->images);
    free(gpu);
}

static gltf_status_t gltf_upload_images(gltf_gpu_t *gpu)
{
    assert(gpu && gpu->asset);
    size_t count = gltf_asset_info(gpu->asset).images;
    if (!count)
        return GLTF_OK;
    gpu->images = calloc(count, sizeof(*gpu->images));
    if (!gpu->images)
        return GLTF_ERR_ALLOC;
    for (size_t i = 0; i < count; i++) {
        const gltf_image_t *image = gltf_asset_image(gpu->asset, i);
        texture_rgba8_t pixels = {
            .pixels = image->pixels,
            .bytes = (size_t)image->width_px * (size_t)image->height_px * sizeof(GLTF_WHITE),
            .width_px = image->width_px,
            .height_px = image->height_px
        };
        texture_status_t status = texture_upload_rgba(&gpu->images[i], pixels, TEXTURE_SRGB);
        if (status != TEXTURE_OK)
            return GLTF_ERR_UPLOAD;
    }
    return GLTF_OK;
}

static gltf_status_t gltf_upload_meshes(gltf_gpu_t *gpu)
{
    assert(gpu && gpu->asset);
    size_t count = gltf_asset_info(gpu->asset).meshes;
    size_t joints = gltf_asset_skeleton(gpu->asset).count;
    if (!count)
        return GLTF_OK;
    gpu->meshes = calloc(count, sizeof(*gpu->meshes));
    if (!gpu->meshes)
        return GLTF_ERR_ALLOC;
    bool needs_white = false;
    for (size_t i = 0; i < count; i++) {
        const gltf_mesh_t *part = gltf_asset_mesh(gpu->asset, i);
        mesh_t *mesh = &gpu->meshes[i];
        mesh_status_t status = MESH_OK;
        if (part->weights)
            status = mesh_upload_skin(mesh, &part->cpu, part->weights, joints);
        else
            status = mesh_upload(mesh, &part->cpu);
        if (status != MESH_OK)
            return GLTF_ERR_UPLOAD;
        needs_white |= nn_is_none(part->image);
    }
    if (!needs_white)
        return GLTF_OK;
    texture_rgba8_t pixel = {
        .pixels = GLTF_WHITE, .bytes = sizeof(GLTF_WHITE), .width_px = 1, .height_px = 1
    };
    texture_status_t status = texture_upload_rgba(&gpu->white, pixel, TEXTURE_SRGB);
    return status == TEXTURE_OK ? GLTF_OK : GLTF_ERR_UPLOAD;
}
