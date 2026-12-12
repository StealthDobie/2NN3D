/* output.c: check texture transfer, scene light and display mapping on the fixture's ridge. */

#include <assert.h>
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "gpu.h"

enum {
    GPU_OUTPUT_X = 188,
    GPU_OUTPUT_Y = 90
};
enum {
    GPU_OUTPUT_MID,
    GPU_OUTPUT_DATA,
    GPU_OUTPUT_BRIGHTER,
    GPU_OUTPUT_BLACK,
    GPU_OUTPUT_BASE,
    GPU_OUTPUT_HIGH,
    GPU_OUTPUT_AMBIENT,
    GPU_OUTPUT_AGX,
    GPU_OUTPUT_COUNT
};

static const scene_material_t GPU_OUTPUT_WHITE = {.tint = {.x = 1, .y = 1, .z = 1}};
static const vec3_t GPU_OUTPUT_DOWN = {.y = -1};

/* Grey and data share the same source bytes. Only the transfer function differs. */
typedef struct {
    size_t ground;
    texture_t grey;
    texture_t data;
} gpu_output_fixture_t;

/* One case for the upward-facing patch under a vertical white sun. */
typedef struct {
    render_tone_t tone;
    float exposure;
    float sun;
    float ambient;
} gpu_output_light_t;

static const gpu_output_light_t GPU_OUTPUT_LIGHTS[GPU_OUTPUT_COUNT] = {
    [GPU_OUTPUT_MID] = {.tone = RENDER_TONE_NONE, .sun = 1, .exposure = 1},
    [GPU_OUTPUT_DATA] = {.tone = RENDER_TONE_NONE, .sun = 1, .exposure = 1},
    [GPU_OUTPUT_BRIGHTER] = {.tone = RENDER_TONE_NONE, .sun = 1, .exposure = 2},
    [GPU_OUTPUT_BLACK] = {.tone = RENDER_TONE_NONE, .sun = 1, .exposure = 0},
    [GPU_OUTPUT_BASE] = {.tone = RENDER_TONE_ACES, .sun = 1, .exposure = 1},
    [GPU_OUTPUT_HIGH] = {.tone = RENDER_TONE_ACES, .sun = 4, .exposure = 1},
    [GPU_OUTPUT_AMBIENT] = {.tone = RENDER_TONE_ACES, .ambient = 4, .exposure = 1},
    [GPU_OUTPUT_AGX] = {.tone = RENDER_TONE_AGX, .ambient = 4, .exposure = 1}
};

/* Load the sRGB and linear views. Release the first if the second fails. */
static gpu_status_t gpu_output_load(gpu_output_fixture_t *fixture);

/* Run all samples on one format. A device without floats tests the fallback twice. */
static gpu_status_t gpu_output_check(game_t *game, const gpu_output_fixture_t *fixture,
                                     bool force);

/* Install one table row's light and source on the fixture ground. */
static gpu_status_t gpu_output_prepare(game_t *game, render_pass_t *pass,
                                       const gpu_output_fixture_t *fixture, size_t index);

/* Return a neutral RGB pixel from the visible ground, or the failing stage's status. */
static gpu_status_t gpu_output_read(game_t *game, uint8_t *out, const render_pass_t *pass,
                                    size_t ground);

/* Choose the appropriate source image for a table row. */
static texture_t gpu_output_texture(const game_t *game, const gpu_output_fixture_t *fixture,
                                     size_t index);

/* Confirm that the scene and target switches give the expected display codes. */
static bool gpu_output_matches(const uint8_t *samples, bool floating);

/* Reject invalid exposure, tone selectors or unrepresentable light before drawing. */
static gpu_status_t gpu_output_invalid_light(game_t *game, render_pass_t pass);

/* Refuse an incomplete texel or unknown colour space before allocating a GPU object. */
static gpu_status_t gpu_output_invalid_texture(void);

gpu_status_t gpu_check_output(game_t *game)
{
    if (game == NULL)
        return GPU_ERR_ARG;
    gpu_output_fixture_t fixture = {.ground = NN_NONE};
    scene_status_t scene = scene_resolve_ref(&game->scene, &fixture.ground, game->ground);
    if (scene != SCENE_OK)
        return GPU_ERR_SCENE;
    gpu_status_t status = gpu_output_invalid_texture();
    if (status != GPU_OK)
        return status;
    status = gpu_output_load(&fixture);
    if (status != GPU_OK)
        return status;
    scene_node_t saved = game->scene.nodes[fixture.ground];
    status = gpu_output_check(game, &fixture, false);
    if (status == GPU_OK)
        status = gpu_output_check(game, &fixture, true);
    game->scene.nodes[fixture.ground] = saved;
    texture_deinit(&fixture.data);
    texture_deinit(&fixture.grey);
    return status;
}

static gpu_status_t gpu_output_load(gpu_output_fixture_t *fixture)
{
    assert(fixture != NULL);
    char path[PATH_BYTES] = {0};
    gpu_status_t status = gpu_asset_path(path, sizeof(path), "assets/grey.ppm");
    if (status != GPU_OK)
        return status;
    texture_status_t load = texture_load_2d(&fixture->grey, path, TEXTURE_SRGB);
    if (load != TEXTURE_OK)
        return GPU_ERR_ASSET;
    load = texture_load_2d(&fixture->data, path, TEXTURE_LINEAR);
    if (load != TEXTURE_OK) {
        texture_deinit(&fixture->grey);
        return GPU_ERR_ASSET;
    }
    return GPU_OK;
}

static gpu_status_t gpu_output_check(game_t *game, const gpu_output_fixture_t *fixture,
                                     bool force)
{
    assert(game != NULL && fixture != NULL);
    render_pass_t pass = {
        .scene = &game->scene, .camera = &game->camera, .force_rgba8 = force,
        .width_px = GPU_WIDTH, .height_px = GPU_HEIGHT,
        .env = {.sun_color = GPU_OUTPUT_WHITE.tint, .light_dir = GPU_OUTPUT_DOWN}
    };
    uint8_t samples[GPU_OUTPUT_COUNT] = {0};
    for (size_t i = 0; i < GPU_OUTPUT_COUNT; ++i) {
        gpu_status_t status = gpu_output_prepare(game, &pass, fixture, i);
        if (status != GPU_OK)
            return status;
        status = gpu_output_read(game, &samples[i], &pass, fixture->ground);
        if (status != GPU_OK)
            return status;
    }
    bool floating = game->renderer.scene_target.floating;
    bool format = floating == (game->renderer.float_supported && !force);
#ifndef __EMSCRIPTEN__
    format = format && (floating != force);
#endif
    bool codes = gpu_output_matches(samples, floating);
    if (!format || !codes)
        return GPU_ERR_PICTURE;
    return gpu_output_invalid_light(game, pass);
}

static gpu_status_t gpu_output_prepare(game_t *game, render_pass_t *pass,
                                       const gpu_output_fixture_t *fixture, size_t index)
{
    assert(game != NULL && pass != NULL && fixture != NULL);
    assert(index < GPU_OUTPUT_COUNT);
    gpu_output_light_t light = GPU_OUTPUT_LIGHTS[index];
    pass->env.tone = light.tone;
    pass->env.exposure = light.exposure;
    pass->env.sun_intensity = light.sun;
    pass->env.ambient = light.ambient;
    texture_t image = gpu_output_texture(game, fixture, index);
    scene_status_t status = scene_set_drawable(&game->scene, fixture->ground, game->ridge, image);
    return status == SCENE_OK ? GPU_OK : GPU_ERR_SCENE;
}

static gpu_status_t gpu_output_read(game_t *game, uint8_t *out, const render_pass_t *pass,
                                    size_t ground)
{
    assert(game != NULL && pass != NULL && out != NULL);
    scene_status_t scene = scene_set_material(&game->scene, ground, GPU_OUTPUT_WHITE);
    if (scene != SCENE_OK)
        return GPU_ERR_SCENE;
    render_status_t status = render_draw(&game->renderer, pass);
    if (status != RENDER_OK)
        return GPU_ERR_RENDER;
    status = render_read_rgba(game->candidate.pixels[0], GPU_WIDTH, GPU_HEIGHT);
    bool clean = render_device_is_ok();
    if (status != RENDER_OK || !clean)
        return GPU_ERR_RENDER;
    const uint8_t *rgb = game->candidate.pixels[GPU_OUTPUT_Y * GPU_WIDTH + GPU_OUTPUT_X];
    for (size_t channel = 1; channel < GPU_RGB; channel++) {
        int32_t difference = rgb[0] - rgb[channel];
        if (abs(difference) > 1)
            return GPU_ERR_PICTURE;
    }
    *out = rgb[0];
    return GPU_OK;
}

static texture_t gpu_output_texture(const game_t *game, const gpu_output_fixture_t *fixture,
                                     size_t index)
{
    assert(game != NULL && fixture != NULL && index < GPU_OUTPUT_COUNT);
    if (index == GPU_OUTPUT_DATA)
        return fixture->data;
    if (index == GPU_OUTPUT_BASE || index == GPU_OUTPUT_HIGH || index == GPU_OUTPUT_AMBIENT)
        return game->white;
    return fixture->grey;
}

static bool gpu_output_matches(const uint8_t *samples, bool floating)
{
    assert(samples != NULL);
    uint8_t mid = samples[GPU_OUTPUT_MID];
    uint8_t linear = samples[GPU_OUTPUT_DATA];
    uint8_t brighter = samples[GPU_OUTPUT_BRIGHTER];
    uint8_t black = samples[GPU_OUTPUT_BLACK];
    uint8_t base = samples[GPU_OUTPUT_BASE];
    uint8_t high = samples[GPU_OUTPUT_HIGH];
    uint8_t ambient = samples[GPU_OUTPUT_AMBIENT];
    uint8_t agx = samples[GPU_OUTPUT_AGX];
    bool passed = mid >= 127 && mid <= 129 && linear >= 187 && linear <= 189 &&
                  brighter > mid && brighter < UINT8_MAX && black == 0 &&
                  base >= 230 && base <= 234 && (floating ? high >= 250 : high == base) &&
                  high < UINT8_MAX && ambient == high && agx >= 193 && agx <= 199;
    printf("%s output %s, sRGB %d data %d doubled %d black %d ACES %d -> %d ambient %d AgX %d\n",
           passed ? "PASS" : "FAIL", floating ? "RGBA16F" : "RGBA8", mid, linear, brighter,
           black, base, high, ambient, agx);
    return passed;
}

static gpu_status_t gpu_output_invalid_light(game_t *game, render_pass_t pass)
{
    assert(game != NULL);
    static const render_env_t invalid[] = {
        {.sun_color.x = NAN},
        {.sun_color.x = FLT_MAX, .sun_intensity = 4},
        {.ambient = -1},
        {.sky_intensity = INFINITY},
        {.sky_ambient.x = -1},
        {.sky_ambient.y = INFINITY},
        {.sky_ambient.z = NAN},
        {.exposure = -1},
        {.exposure = NAN},
        {.tone = (render_tone_t)(RENDER_TONE_NONE + 1)}
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        pass.env = invalid[i];
        pass.env.light_dir = GPU_OUTPUT_DOWN;
        render_status_t status = render_draw(&game->renderer, &pass);
        if (status != RENDER_ERR_ARG || game->renderer.stats.draw_calls != 0)
            return GPU_ERR_RENDER;
    }
    return render_device_is_ok() ? GPU_OK : GPU_ERR_RENDER;
}

static gpu_status_t gpu_output_invalid_texture(void)
{
    static const uint8_t pixel[GPU_RGBA] = {0};
    static const struct {
        texture_space_t space;
        size_t bytes;
    } invalid[] = {
        {.space = TEXTURE_SRGB, .bytes = sizeof(pixel) - 1},
        {.space = (texture_space_t)(TEXTURE_SRGB + 1), .bytes = sizeof(pixel)}
    };
    texture_rgba8_t image = {.pixels = pixel, .width_px = 1, .height_px = 1};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        image.bytes = invalid[i].bytes;
        texture_t texture = texture_empty();
        texture_status_t status = texture_upload_rgba(&texture, image, invalid[i].space);
        if (status != TEXTURE_ERR_ARG || texture_is_live(texture)) {
            texture_deinit(&texture);
            return GPU_ERR_RENDER;
        }
    }
    return render_device_is_ok() ? GPU_OK : GPU_ERR_RENDER;
}
