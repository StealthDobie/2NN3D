/* radiance.c: isolate baked, live and specular light from one red sphere. */

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#include "gpu.h"
#include "nn3d/mesh_gpu.h"
#include "nn3d/radiance.h"

enum {
    GPU_RADIANCE_RED = 0,
    GPU_RADIANCE_GREEN = 1,
    GPU_RADIANCE_MARGIN = 2,
    GPU_RADIANCE_CENTER = GPU_HEIGHT / 2 * GPU_WIDTH + GPU_WIDTH / 2,
    GPU_RADIANCE_SIDE = GPU_RADIANCE_CENTER + GPU_WIDTH / 3
};

static const vec3_t GPU_RADIANCE_QUAD = {.x = 3, .y = 2, .z = -4};
static const float GPU_RADIANCE_ROUGHNESS = 0.3f;
static const float GPU_RADIANCE_AMBIENT = 0.08f;
static const radiance_cfg_t GPU_RADIANCE_FIELD = {
    .center = {.z = -3}, .half_extent_m = 3,
    .light_dir = {.z = 1}, .sun = {1, 1, 1},
    .count = 1,
    .spheres = {
        {.center = {.z = -2}, .radius_m = 0.9f, .albedo = {.x = 1}, .emission = 1}
    }
};

/* Borrow a white quad, then restore the unlit path after releasing its radiance field. */
static gpu_status_t gpu_radiance_run(game_t *game, gpu_quad_t *quad);

/* Only a successful replacement may retire the live atlas of a borrowed field. */
static gpu_status_t gpu_radiance_rebake(radiance_field_t *field);

/* Run each mode in isolation on the same borrowed field. */
static gpu_status_t gpu_radiance_modes(game_t *game, render_pass_t pass,
                                        const radiance_field_t *field);

/* Check a red centre response, then distinguish directivity from live relighting. */
static gpu_status_t gpu_radiance_sample(game_t *game, render_pass_t pass, radiance_pass_t mode);

/* Render the supplied bypass state. Reject any change to the reference pixels. */
static gpu_status_t gpu_radiance_bypass(game_t *game, const render_pass_t *pass);

/* Reject a released field before verifying byte-identical output without it. */
static gpu_status_t gpu_radiance_teardown(game_t *game, render_pass_t pass,
                                           const radiance_field_t *field);

gpu_status_t gpu_check_radiance(game_t *game)
{
    if (!game)
        return GPU_ERR_ARG;
    gpu_quad_t *quad = calloc(1, sizeof(*quad));
    if (!quad)
        return GPU_ERR_ALLOC;
    gpu_status_t status = gpu_quad_init(quad, game, GPU_RADIANCE_QUAD);
    if (status == GPU_OK)
        status = gpu_radiance_run(game, quad);
    mesh_deinit(&quad->mesh);
    free(quad);
    return status;
}

static gpu_status_t gpu_radiance_run(game_t *game, gpu_quad_t *quad)
{
    assert(game && quad);
    scene_material_t material = scene_material_default();
    material.roughness = GPU_RADIANCE_ROUGHNESS;
    if (scene_set_material(&quad->scene, quad->surface, material) != SCENE_OK)
        return GPU_ERR_SCENE;
    /* The sun reaches the sphere's near side but cannot directly light the +Z quad. */
    render_pass_t pass = {
        .scene = &quad->scene, .camera = &quad->camera,
        .width_px = GPU_WIDTH, .height_px = GPU_HEIGHT,
        .env = {
            .light_dir = GPU_RADIANCE_FIELD.light_dir, .sun_color = GPU_RADIANCE_FIELD.sun,
            .sun_intensity = 1, .ambient = GPU_RADIANCE_AMBIENT,
            .exposure = 1, .tone = RENDER_TONE_NONE
        }
    };
    gpu_status_t status = gpu_read_pass(&game->renderer, &game->baseline, &pass);
    if (status != GPU_OK)
        return status;
    radiance_field_t field = {0};
    if (radiance_bake(&field, &GPU_RADIANCE_FIELD) != RADIANCE_OK)
        return GPU_ERR_RENDER;
    status = gpu_radiance_rebake(&field);
    if (status == GPU_OK)
        status = gpu_radiance_modes(game, pass, &field);
    uint32_t atlas = field.atlas.id;
    radiance_deinit(&field);
    if (status != GPU_OK)
        return status;
    if (render_device_count_objects(atlas, 0, 0) != 0)
        return GPU_ERR_RENDER;
    return gpu_radiance_teardown(game, pass, &field);
}

static gpu_status_t gpu_radiance_rebake(radiance_field_t *field)
{
    assert(field && field->atlas.id);
    const radiance_pass_t pass = {.field = field, .baked = 1};
    uint64_t previous = radiance_revision(&pass);
    uint32_t atlas = field->atlas.id;
    radiance_cfg_t invalid = GPU_RADIANCE_FIELD;
    invalid.spheres[0].radius_m = 0;
    radiance_status_t status = radiance_bake(field, &invalid);
    if (status != RADIANCE_ERR_ARG || !previous || radiance_revision(&pass) != previous)
        return GPU_ERR_RUN;
    if (field->atlas.id != atlas || render_device_count_objects(atlas, 0, 0) != 1)
        return GPU_ERR_RENDER;
    status = radiance_bake(field, &GPU_RADIANCE_FIELD);
    if (status != RADIANCE_OK)
        return GPU_ERR_RENDER;
    uint64_t current = radiance_revision(&pass);
    if (!current || current == previous)
        return GPU_ERR_RUN;
    return render_device_count_objects(atlas, 0, 0) == 0 ? GPU_OK : GPU_ERR_RENDER;
}

static gpu_status_t gpu_radiance_modes(game_t *game, render_pass_t pass,
                                        const radiance_field_t *field)
{
    assert(game && field);
    const radiance_pass_t modes[] = {
        {.field = field, .baked = 1},
        {.field = field, .realtime = 1},
        {.field = field, .traced = 1}
    };
    for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); ++i) {
        gpu_status_t status = gpu_radiance_sample(game, pass, modes[i]);
        if (status != GPU_OK)
            return status;
    }
    const radiance_pass_t disabled = {.field = field};
    pass.radiance = &disabled;
    return gpu_radiance_bypass(game, &pass);
}

static gpu_status_t gpu_radiance_sample(game_t *game, render_pass_t pass, radiance_pass_t mode)
{
    assert(game && mode.field);
    pass.radiance = &mode;
    gpu_status_t status = gpu_read_pass(&game->renderer, &game->candidate, &pass);
    if (status != GPU_OK)
        return status;
    const uint8_t *center = game->candidate.pixels[GPU_RADIANCE_CENTER];
    uint8_t lit = center[GPU_RADIANCE_RED];
    uint8_t base = game->baseline.pixels[GPU_RADIANCE_CENTER][GPU_RADIANCE_RED];
    if (lit <= base + GPU_RADIANCE_MARGIN || lit <= center[GPU_RADIANCE_GREEN])
        return GPU_ERR_PICTURE;
    if (mode.traced > 0) {
        /* The centre ray hits the sphere. The side ray misses it. */
        uint8_t side = game->candidate.pixels[GPU_RADIANCE_SIDE][GPU_RADIANCE_RED];
        return lit > side + GPU_RADIANCE_MARGIN ? GPU_OK : GPU_ERR_PICTURE;
    }
    pass.env.sun_intensity = 0;
    status = gpu_read_pass(&game->renderer, &game->candidate, &pass);
    if (status != GPU_OK)
        return status;
    uint8_t dark = game->candidate.pixels[GPU_RADIANCE_CENTER][GPU_RADIANCE_RED];
    bool correct = mode.baked > 0 ? lit == dark : lit > dark + GPU_RADIANCE_MARGIN;
    return correct ? GPU_OK : GPU_ERR_PICTURE;
}

static gpu_status_t gpu_radiance_bypass(game_t *game, const render_pass_t *pass)
{
    assert(game && pass);
    gpu_status_t status = gpu_read_pass(&game->renderer, &game->candidate, pass);
    if (status != GPU_OK)
        return status;
    bool same = memcmp(&game->candidate, &game->baseline, sizeof(game->candidate)) == 0;
    return same ? GPU_OK : GPU_ERR_PICTURE;
}

static gpu_status_t gpu_radiance_teardown(game_t *game, render_pass_t pass,
                                           const radiance_field_t *field)
{
    assert(game && field);
    const radiance_pass_t released = {.field = field, .baked = 1};
    pass.radiance = &released;
    render_status_t invalid = render_draw(&game->renderer, &pass);
    if (invalid != RENDER_ERR_ARG || !render_device_is_ok())
        return GPU_ERR_RUN;
    pass.radiance = NULL;
    return gpu_radiance_bypass(game, &pass);
}
