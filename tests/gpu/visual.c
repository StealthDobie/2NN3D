/* visual.c: check scene-wide shading and per-node isolation on a shared quad mesh. */

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gpu.h"
#include "nn3d/mesh_gpu.h"

enum {
    GPU_VISUAL_LEFT = 1,
    GPU_VISUAL_INSTANCE = 2,
    GPU_VISUAL_RIGHT = 4,
    GPU_VISUAL_SKY = 8,
    GPU_VISUAL_SOLIDS = GPU_VISUAL_LEFT | GPU_VISUAL_INSTANCE | GPU_VISUAL_RIGHT,
    GPU_VISUAL_FRAME = GPU_VISUAL_SOLIDS | GPU_VISUAL_SKY,
    GPU_VISUAL_CENTER = GPU_HEIGHT / 2 * GPU_WIDTH + GPU_WIDTH / 2,
    GPU_VISUAL_OFFSET_PX = 70,
    GPU_VISUAL_WATER_ROW = GPU_HEIGHT / 7,
    GPU_VISUAL_CLOUD_ROW = GPU_HEIGHT - 1 - GPU_VISUAL_WATER_ROW,
    GPU_VISUAL_CLOUD_MIN_PX = GPU_WIDTH / 5,
    GPU_VISUAL_PATCH_RADIUS = 8,
    GPU_VISUAL_PATCH_SAMPLES = 16,
    GPU_VISUAL_MARGIN = 2
};

static const vec3_t GPU_VISUAL_SHAPE = {.x = 0.6f, .y = 0.6f, .z = -4};
static const vec3_t GPU_VISUAL_OFFSET = {.x = 1.5f};
static const scene_material_t GPU_VISUAL_MATTE = {.tint = {1, 1, 1}};
static const instance_t GPU_VISUAL_ITEM = {.tint = {1, 1, 1}, .scale = 1};
static const instance_cell_t GPU_VISUAL_CELL = {.max_scale = 1, .count = 1};
/* Each +Z receiver's centre ray meets a red emitter at half the camera depth. */
static const radiance_cfg_t GPU_VISUAL_FIELD = {
    .center = {.z = -3}, .half_extent_m = 4, .light_dir = {.z = 1}, .sun = {1, 1, 1},
    .count = 3,
    .spheres = {
        {.center = {.x = -2.25f, .z = -2}, .radius_m = 0.8f, .albedo = {.x = 1}, .emission = 1},
        {.center = {.z = -2}, .radius_m = 0.8f, .albedo = {.x = 1}, .emission = 1},
        {.center = {.x = 2.25f, .z = -2}, .radius_m = 0.8f, .albedo = {.x = 1}, .emission = 1}
    }
};
static const render_env_t GPU_VISUAL_ENV = {
    .clear_color = {0.1f, 0.1f, 0.1f}, .light_dir = {.z = 1}, .sun_color = {1, 1, 1},
    .sun_intensity = 1, .ambient = 0.15f, .sky_intensity = 1,
    .exposure = 1, .tone = RENDER_TONE_NONE
};

/* Each isolated gain has a diagnostic name. */
typedef struct {
    const char *label;
    visual_surface_t surface;
} gpu_visual_layer_t;

/* Keep the unmodified frame and scene off the browser stack. Slots borrow one mesh. */
typedef struct {
    gpu_quad_t quad;
    nn_ref_t left;
    radiance_field_t field;
    gpu_frame_t original;
} gpu_visual_t;

/* Place a diffuse mesh left of the centre instance, GGX on the right. Requires a live quad. */
static gpu_status_t gpu_visual_place(gpu_visual_t *test, texture_t white);

/* Compare an unmodified pass before and after the controls on the required game fixture. */
static gpu_status_t gpu_visual_run(gpu_visual_t *test, game_t *game);

/* Give the borrowed fixture a still horizontal mirror. Propagate capture failures. */
static gpu_status_t gpu_visual_clouds(game_t *game, render_pass_t pass);

/* Verify in-place changes to sky cover reach the borrowed mirror only once. */
static gpu_status_t gpu_visual_weather(game_t *game, render_pass_t pass);

/* Sampling the same cloud phase must reuse the mirror. Drift updates both views. */
static gpu_status_t gpu_visual_drift(game_t *game, render_pass_t pass);

/* Check one unobstructed sky or reflection row in the two borrowed frames. */
static bool gpu_visual_has_clouds(const game_t *game, size_t row);

/* Check the required fixture's override boundaries. Return GPU_ERR_RUN on validation failure. */
static gpu_status_t gpu_visual_controls(game_t *game, render_pass_t pass, nn_ref_t left);

/* Check one gain at a time in the required scene, then isolate it to the left node. */
static gpu_status_t gpu_visual_layers(game_t *game, render_pass_t pass, nn_ref_t left);

/* Compare the specified layer on all receivers against a single overridden mesh.
 * The fixture and layer are required. Propagate readback failures or target mismatches. */
static gpu_status_t gpu_visual_scope(game_t *game, render_pass_t pass, nn_ref_t left,
                                     const gpu_visual_layer_t *layer);

/* Read one pass, comparing its changed regions to the expected mask. Requires both frames. */
static gpu_status_t gpu_visual_expect(game_t *game, const render_pass_t *pass,
                                      unsigned expected, const char *label);

/* Require a patch of changed samples for relief, but allow no change on unrelated nodes. */
static bool gpu_visual_patch(const game_t *game, size_t center, bool active);

/* Count a sample as changed beyond the dither tolerance on any display channel. */
static bool gpu_visual_has_change(const game_t *game, size_t sample);

gpu_status_t gpu_check_visual(game_t *game)
{
    if (!game)
        return GPU_ERR_ARG;
    gpu_visual_t *test = calloc(1, sizeof(*test));
    if (!test)
        return GPU_ERR_ALLOC;
    gpu_status_t status = gpu_quad_init(&test->quad, game, GPU_VISUAL_SHAPE);
    if (status == GPU_OK)
        status = gpu_visual_place(test, game->white);
    if (status == GPU_OK)
        status = gpu_visual_run(test, game);
    radiance_deinit(&test->field);
    mesh_deinit(&test->quad.mesh);
    free(test);
    return status;
}

static gpu_status_t gpu_visual_place(gpu_visual_t *test, texture_t white)
{
    assert(test && white.id);
    gpu_quad_t *quad = &test->quad;
    scene_t *scene = &quad->scene;
    size_t left = quad->surface;
    assert(left < scene->count);
    vec3_t offset = vec_scale(GPU_VISUAL_OFFSET, -1);
    if (scene_set_position(scene, left, offset) != SCENE_OK)
        return GPU_ERR_SCENE;
    if (scene_set_material(scene, left, GPU_VISUAL_MATTE) != SCENE_OK)
        return GPU_ERR_SCENE;
    if (scene_capture_ref(scene, &test->left, left) != SCENE_OK)
        return GPU_ERR_SCENE;
    size_t right = NN_NONE;
    if (scene_add(scene, &right, NN_NONE) != SCENE_OK)
        return GPU_ERR_SCENE;
    if (scene_set_drawable(scene, right, quad->mesh, white) != SCENE_OK)
        return GPU_ERR_SCENE;
    if (scene_set_position(scene, right, GPU_VISUAL_OFFSET) != SCENE_OK)
        return GPU_ERR_SCENE;
    scene_update(scene);
    return GPU_OK;
}

static gpu_status_t gpu_visual_run(gpu_visual_t *test, game_t *game)
{
    assert(test && game);
    assert(test->left.generation);
    render_batch_t batch = {
        .mesh = test->quad.mesh, .texture = game->white, .material = GPU_VISUAL_MATTE,
        .instances = &GPU_VISUAL_ITEM, .count = 1, .cells = &GPU_VISUAL_CELL, .cell_count = 1
    };
    render_pass_t pass = {
        .camera = &test->quad.camera, .scene = &test->quad.scene, .env = GPU_VISUAL_ENV,
        .width_px = GPU_WIDTH, .height_px = GPU_HEIGHT, .batches = &batch, .batch_count = 1
    };
    gpu_status_t status = gpu_read_pass(&game->renderer, &test->original, &pass);
    if (status != GPU_OK)
        return status;
    radiance_status_t baked = radiance_bake(&test->field, &GPU_VISUAL_FIELD);
    if (baked != RADIANCE_OK)
        return GPU_ERR_RENDER;
    radiance_pass_t light = {.field = &test->field};
    pass.radiance = &light;
    status = gpu_visual_controls(game, pass, test->left);
    if (status != GPU_OK)
        return status;
    pass.radiance = NULL;
    status = gpu_read_pass(&game->renderer, &game->candidate, &pass);
    if (status != GPU_OK)
        return status;
    bool restored = memcmp(&game->candidate, &test->original, sizeof(test->original)) == 0;
    return restored ? gpu_visual_clouds(game, pass) : GPU_ERR_PICTURE;
}

static gpu_status_t gpu_visual_clouds(game_t *game, render_pass_t pass)
{
    assert(game && pass.camera);
    assert(!pass.mirror && !pass.daylight);
    mirror_surface_t surface = {.center = {.y = -1, .z = -5}, .half_extent_m = 4};
    if (mirror_create(&surface.resource) != MIRROR_OK)
        return GPU_ERR_RENDER;
    pass.mirror = &surface;
    /* Untracked batches invalidate every capture. Isolate the daylight changes. */
    pass.batches = NULL;
    pass.batch_count = 0;
    gpu_status_t status = gpu_visual_weather(game, pass);
    mirror_destroy(surface.resource);
    return status;
}

static gpu_status_t gpu_visual_weather(game_t *game, render_pass_t pass)
{
    assert(game && pass.mirror);
    const mirror_surface_t *surface = pass.mirror;
    assert(surface->resource);
    daylight_t day = {
        .direction = {.y = 0.6f, .z = -0.8f},
        .colors = {.horizon = {0.25f, 0.3f, 0.4f}, .zenith = {0.05f, 0.11f, 0.35f},
                   .sun = {1, 0.8f, 0.6f}, .intensity = 1}
    };
    pass.daylight = &day;
    gpu_status_t status = gpu_read_pass(&game->renderer, &game->baseline, &pass);
    if (status != GPU_OK)
        return status;
    day.cloud_cover = 1;
    status = gpu_read_pass(&game->renderer, &game->candidate, &pass);
    if (status != GPU_OK)
        return status;
    if (!gpu_visual_has_clouds(game, GPU_VISUAL_CLOUD_ROW) ||
        !gpu_visual_has_clouds(game, GPU_VISUAL_WATER_ROW))
        return GPU_ERR_PICTURE;
    status = gpu_read_pass(&game->renderer, &game->candidate, &pass);
    if (status != GPU_OK)
        return status;
    mirror_stats_t counts = mirror_stats(surface->resource);
    if (counts.draws != 2 || counts.reuses != 1)
        return GPU_ERR_RUN;
    day.cloud_cover = 0;
    status = gpu_read_pass(&game->renderer, &game->candidate, &pass);
    if (status != GPU_OK)
        return status;
    bool restored = memcmp(&game->candidate, &game->baseline, sizeof(game->candidate)) == 0;
    return restored ? gpu_visual_drift(game, pass) : GPU_ERR_PICTURE;
}

static gpu_status_t gpu_visual_drift(game_t *game, render_pass_t pass)
{
    assert(game && pass.mirror && pass.daylight);
    daylight_t day = *pass.daylight;
    day.cloud_cover = 0.67f;
    visual_settings_t visual = visual_defaults();
    visual.cloudshadow = 1;
    /* A flat, fully reflecting plane isolates sky motion from water animation. */
    visual.reflection = 1;
    visual.fresnel = 0;
    visual.waves = 0;
    visual.displacement = 0;
    visual.glint = 0;
    visual.grain = 0;
    pass.daylight = &day;
    pass.visual = &visual;
    gpu_status_t status = gpu_read_pass(&game->renderer, &game->baseline, &pass);
    if (status != GPU_OK)
        return status;
    mirror_stats_t start = mirror_stats(pass.mirror->resource);
    pass.time_s = 0.03125f;
    status = gpu_read_pass(&game->renderer, &game->candidate, &pass);
    if (status != GPU_OK)
        return status;
    mirror_stats_t held = mirror_stats(pass.mirror->resource);
    if (held.draws != start.draws || held.reuses != start.reuses + 1)
        return GPU_ERR_RUN;
    pass.time_s = 14;
    status = gpu_read_pass(&game->renderer, &game->candidate, &pass);
    if (status != GPU_OK)
        return status;
    mirror_stats_t next = mirror_stats(pass.mirror->resource);
    if (next.draws != held.draws + 1)
        return GPU_ERR_RUN;
    if (!gpu_visual_has_clouds(game, GPU_VISUAL_CLOUD_ROW) ||
        !gpu_visual_has_clouds(game, GPU_VISUAL_WATER_ROW))
        return GPU_ERR_PICTURE;
    return GPU_OK;
}

static bool gpu_visual_has_clouds(const game_t *game, size_t row)
{
    assert(game);
    assert(row < GPU_HEIGHT);
    size_t changed = 0;
    for (size_t x = 0; x < GPU_WIDTH; ++x) {
        if (gpu_visual_has_change(game, row * GPU_WIDTH + x))
            ++changed;
    }
    if (changed < GPU_VISUAL_CLOUD_MIN_PX)
        fprintf(stderr, "FAIL visual weather row %zu changed %zu pixels\n", row, changed);
    return changed >= GPU_VISUAL_CLOUD_MIN_PX;
}

static gpu_status_t gpu_visual_controls(game_t *game, render_pass_t pass, nn_ref_t left)
{
    assert(game && pass.radiance);
    assert(left.generation);
    visual_settings_t visual = visual_defaults();
    visual.surface = (visual_surface_t){0};
    visual.bloom = 0;
    visual.grain = 0;
    visual.halation = 0;
    pass.visual = &visual;
    visual.exposure = NAN;
    render_status_t invalid = render_draw(&game->renderer, &pass);
    if (invalid != RENDER_ERR_ARG || !render_device_is_ok())
        return GPU_ERR_RUN;
    visual.exposure = 0.5f;
    gpu_status_t status = gpu_read_pass(&game->renderer, &game->baseline, &pass);
    if (status != GPU_OK)
        return status;
    status = gpu_visual_layers(game, pass, left);
    if (status != GPU_OK)
        return status;
    status = gpu_visual_expect(game, &pass, 0, "removed override");
    if (status != GPU_OK)
        return status;
    visual.exposure = 1;
    status = gpu_visual_expect(game, &pass, GPU_VISUAL_FRAME, "camera exposure");
    if (status != GPU_OK)
        return status;
    /* Face the receivers towards the sun. The two local air effects should affect
     * those surfaces but leave the clear-colour sample untouched. */
    visual.exposure = 0.5f;
    pass.env.light_dir = vec_make(0, -0.8f, -0.6f);
    /* Over just four metres, use a bright blue source to distinguish a thin volume
     * from display quantization. Only the scattering intensity changes between draws. */
    pass.env.fog_color = vec_make(0.1f, 0.3f, 4);
    status = gpu_read_pass(&game->renderer, &game->baseline, &pass);
    if (status != GPU_OK)
        return status;
    visual.volumetrics = 1;
    status = gpu_visual_expect(game, &pass, GPU_VISUAL_SOLIDS, "local mist");
    if (status != GPU_OK)
        return status;
    visual.volumetrics = 0;
    visual.cloudshadow = 1;
    return gpu_visual_expect(game, &pass, GPU_VISUAL_SOLIDS, "cloud shadows");
}

static gpu_status_t gpu_visual_layers(game_t *game, render_pass_t pass, nn_ref_t left)
{
    assert(game && pass.visual);
    assert(left.generation);
    static const gpu_visual_layer_t layers[] = {
        {.label = "wet", .surface = {.wet = 1}},
        {.label = "baked", .surface = {.baked = 1}},
        {.label = "bounce", .surface = {.realtime = 1}},
        {.label = "traced", .surface = {.traced = 1}},
        {.label = "microrelief", .surface = {.microrelief = 1}},
        {.label = "crevice", .surface = {.crevice = 1}},
        {.label = "secondary bounce", .surface = {.bounce = 1}},
        {.label = "local probes", .surface = {.probes = 1}}
    };
    for (size_t i = 0; i < sizeof(layers) / sizeof(layers[0]); ++i) {
        gpu_status_t status = gpu_visual_scope(game, pass, left, &layers[i]);
        if (status != GPU_OK)
            return status;
    }
    return GPU_OK;
}

static gpu_status_t gpu_visual_scope(game_t *game, render_pass_t pass, nn_ref_t left,
                                     const gpu_visual_layer_t *layer)
{
    assert(game && pass.visual);
    assert(layer && layer->label);
    visual_settings_t visual = *pass.visual;
    pass.visual = &visual;
    visual.surface = layer->surface;
    gpu_status_t status = gpu_visual_expect(game, &pass, GPU_VISUAL_SOLIDS, layer->label);
    if (status != GPU_OK)
        return status;
    visual_override_t edit = {.node = left, .surface = layer->surface};
    visual.surface = (visual_surface_t){0};
    visual.overrides = &edit;
    visual.override_count = 1;
    return gpu_visual_expect(game, &pass, GPU_VISUAL_LEFT, layer->label);
}

static gpu_status_t gpu_visual_expect(game_t *game, const render_pass_t *pass,
                                      unsigned expected, const char *label)
{
    assert(game && pass && label);
    assert(pass->visual);
    gpu_status_t status = gpu_read_pass(&game->renderer, &game->candidate, pass);
    if (status != GPU_OK)
        return status;
    unsigned mask = 0;
    size_t left = GPU_VISUAL_CENTER - GPU_VISUAL_OFFSET_PX;
    size_t right = GPU_VISUAL_CENTER + GPU_VISUAL_OFFSET_PX;
    if (gpu_visual_patch(game, left, (expected & GPU_VISUAL_LEFT) != 0))
        mask |= GPU_VISUAL_LEFT;
    if (gpu_visual_patch(game, GPU_VISUAL_CENTER, (expected & GPU_VISUAL_INSTANCE) != 0))
        mask |= GPU_VISUAL_INSTANCE;
    if (gpu_visual_patch(game, right, (expected & GPU_VISUAL_RIGHT) != 0))
        mask |= GPU_VISUAL_RIGHT;
    if (gpu_visual_has_change(game, GPU_WIDTH))
        mask |= GPU_VISUAL_SKY;
    if (mask == expected)
        return GPU_OK;
    fprintf(stderr, "FAIL visual %s changed mask %u, expected %u\n", label, mask, expected);
    return GPU_ERR_PICTURE;
}

static bool gpu_visual_patch(const game_t *game, size_t center, bool active)
{
    assert(game && center < GPU_PIXELS);
    size_t start = center - GPU_VISUAL_PATCH_RADIUS * (GPU_WIDTH + 1);
    size_t changed = 0;
    for (size_t y = 0; y <= 2 * GPU_VISUAL_PATCH_RADIUS; ++y) {
        for (size_t x = 0; x <= 2 * GPU_VISUAL_PATCH_RADIUS; ++x) {
            if (gpu_visual_has_change(game, start + y * GPU_WIDTH + x))
                ++changed;
        }
    }
    return active ? changed >= GPU_VISUAL_PATCH_SAMPLES : changed != 0;
}

static bool gpu_visual_has_change(const game_t *game, size_t sample)
{
    assert(game);
    assert(sample < GPU_PIXELS);
    const uint8_t *before = game->baseline.pixels[sample];
    const uint8_t *after = game->candidate.pixels[sample];
    for (size_t i = 0; i < GPU_RGB; ++i) {
        if (abs(before[i] - after[i]) > GPU_VISUAL_MARGIN)
            return true;
    }
    return false;
}
