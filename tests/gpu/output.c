/* output.c: check texture transfer, scene light and display mapping on the fixture's ridge. */

#include <assert.h>
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "gpu.h"

enum {
    GPU_OUTPUT_X = 188,
    GPU_OUTPUT_Y = 90,
    GPU_OUTPUT_GROUND = GPU_OUTPUT_Y * GPU_WIDTH + GPU_OUTPUT_X,
    GPU_OUTPUT_SKY = (GPU_HEIGHT - 1) * GPU_WIDTH + GPU_OUTPUT_X,
    GPU_OUTPUT_PATCH_PX = 32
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
static const vec3_t GPU_OUTPUT_ORANGE = {.x = 1, .y = 0.5f, .z = 0};

/* Grey and data share the same source bytes. Only the transfer function differs. */
typedef struct {
    size_t ground;
    texture_t grey;
    texture_t data;
    skybox_t sky;
} gpu_output_fixture_t;

/* Invalid transfers must fail before allocating a texture. */
typedef struct {
    texture_space_t space;
    size_t bytes;
    int32_t width_px;
    int32_t height_px;
    texture_status_t expected;
} gpu_output_invalid_t;

/* One case for the upward-facing patch under a vertical white sun. */
typedef struct {
    render_tone_t tone;
    float exposure;
    float sun;
    float ambient;
} gpu_output_light_t;

/* Meter rows use 18% grey plus one camera stop. Shoulder rows use a warm 4:2:1 patch. */
typedef struct {
    bool meter;
    float exposure;
    float shoulder;
    uint8_t expected[GPU_RGB];
} gpu_output_patch_t;

/* Exposure response of a uniform linear patch over a sequence of frames. */
typedef struct {
    float time_s;
    float light;
    float strength;
    uint8_t expected;
} gpu_output_step_t;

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

/* Load an empty caller fixture. Release partial assets on GPU_ERR_ASSET. */
static gpu_status_t gpu_output_init(gpu_output_fixture_t *fixture);

/* Release the borrowed fixture's assets. The fixture may be partially initialized. */
static void gpu_output_deinit(gpu_output_fixture_t *fixture);

/* Run all samples on one format. A device without floats tests the fallback twice. */
static gpu_status_t gpu_output_check(game_t *game, const gpu_output_fixture_t *fixture,
                                     bool force);

/* Install one table row's light and source on the fixture ground. */
static gpu_status_t gpu_output_prepare(game_t *game, render_pass_t *pass,
                                       const gpu_output_fixture_t *fixture, size_t index);

/* Render into the live game's scratch frame. Propagate scene or render failures. */
static gpu_status_t gpu_output_capture(game_t *game, const render_pass_t *pass, size_t ground);

/* Read the neutral ground code into required caller storage. Reject colour casts. */
static gpu_status_t gpu_output_read(game_t *game, uint8_t *out, const render_pass_t *pass,
                                    size_t ground);

/* Choose the appropriate source image for a table row. */
static texture_t gpu_output_texture(const game_t *game, const gpu_output_fixture_t *fixture,
                                     size_t index);

/* Confirm that the scene and target switches give the expected display codes. */
static bool gpu_output_matches(const uint8_t *samples, bool floating);

/* Exercise the exposure controls on the live fixture. Propagate render or pixel errors. */
static gpu_status_t gpu_output_exposure(game_t *game, render_pass_t pass);

/* Read one display patch on the borrowed game. Return GPU_ERR_PICTURE on a mismatch. */
static gpu_status_t gpu_output_patch(game_t *game, render_pass_t pass, gpu_output_patch_t patch);

/* Compare sharp and diffused edges, then meter a camera-only scene on this colour format. */
static gpu_status_t gpu_output_lens(game_t *game, render_pass_t pass);

/* Check the temporal response to cuts, reversals and disabling on a clear-only view. */
static gpu_status_t gpu_output_adapt(game_t *game, render_pass_t pass);

/* Check a coloured sun against two sky levels on a live fixture. Propagate capture errors. */
static gpu_status_t gpu_output_lighting(game_t *game, const gpu_output_fixture_t *fixture,
                                        render_pass_t pass);

/* Compare sky intensity against the lit ground in a borrowed frame. Fail with GPU_ERR_PICTURE. */
static gpu_status_t gpu_output_check_colors(const gpu_frame_t *frame, uint8_t sky);

/* Require consecutive display codes across a flat half-green patch of a borrowed frame. */
static bool gpu_output_has_dither(const gpu_frame_t *frame);

/* Reject invalid exposure, tone selectors or unrepresentable light before drawing. */
static gpu_status_t gpu_output_invalid_light(game_t *game, render_pass_t pass);

/* Check that invalid uploads return the documented error without creating a texture. */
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
    status = gpu_output_init(&fixture);
    if (status != GPU_OK)
        return status;
    scene_node_t saved = game->scene.nodes[fixture.ground];
    status = gpu_output_check(game, &fixture, false);
    if (status == GPU_OK) {
        status = gpu_output_check(game, &fixture, true);
    }
    game->scene.nodes[fixture.ground] = saved;
    gpu_output_deinit(&fixture);
    return status;
}

static gpu_status_t gpu_output_init(gpu_output_fixture_t *fixture)
{
    assert(fixture != NULL);
    assert(fixture->ground != NN_NONE);
    char path[PATH_BYTES] = {0};
    gpu_status_t status = gpu_asset_path(path, sizeof(path), "assets/grey.ppm");
    if (status != GPU_OK)
        return status;
    const char *faces[TEXTURE_CUBE_FACES] = {0};
    for (size_t i = 0; i < TEXTURE_CUBE_FACES; ++i) {
        faces[i] = path;
    }
    skybox_status_t sky = skybox_load(&fixture->sky, faces);
    if (sky != SKYBOX_OK)
        return GPU_ERR_ASSET;
    texture_status_t load = texture_load_2d(&fixture->grey, path, TEXTURE_SRGB);
    if (load == TEXTURE_OK) {
        load = texture_load_2d(&fixture->data, path, TEXTURE_LINEAR);
    }
    if (load != TEXTURE_OK) {
        gpu_output_deinit(fixture);
        return GPU_ERR_ASSET;
    }
    return GPU_OK;
}

static void gpu_output_deinit(gpu_output_fixture_t *fixture)
{
    assert(fixture != NULL);
    skybox_deinit(&fixture->sky);
    texture_deinit(&fixture->data);
    texture_deinit(&fixture->grey);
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
    gpu_status_t exposure = gpu_output_exposure(game, pass);
    if (exposure != GPU_OK)
        return exposure;
    gpu_status_t lens = gpu_output_lens(game, pass);
    if (lens != GPU_OK)
        return lens;
    gpu_status_t lighting = gpu_output_lighting(game, fixture, pass);
    if (lighting != GPU_OK)
        return lighting;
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

static gpu_status_t gpu_output_capture(game_t *game, const render_pass_t *pass, size_t ground)
{
    assert(game != NULL && pass != NULL);
    assert(ground != NN_NONE);
    scene_status_t scene = scene_set_material(&game->scene, ground, GPU_OUTPUT_WHITE);
    if (scene != SCENE_OK)
        return GPU_ERR_SCENE;
    render_status_t status = render_draw(&game->renderer, pass);
    if (status != RENDER_OK)
        return GPU_ERR_RENDER;
    status = render_read_rgba(game->candidate.pixels[0], GPU_WIDTH, GPU_HEIGHT);
    bool clean = render_device_is_ok();
    return status == RENDER_OK && clean ? GPU_OK : GPU_ERR_RENDER;
}

static gpu_status_t gpu_output_read(game_t *game, uint8_t *out, const render_pass_t *pass,
                                    size_t ground)
{
    assert(game != NULL && pass != NULL && out != NULL);
    gpu_status_t status = gpu_output_capture(game, pass, ground);
    if (status != GPU_OK)
        return status;
    const uint8_t *rgb = game->candidate.pixels[GPU_OUTPUT_GROUND];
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

static gpu_status_t gpu_output_exposure(game_t *game, render_pass_t pass)
{
    assert(game && !pass.sky);
    assert(pass.scene == &game->scene);
    static const gpu_output_patch_t patches[] = {
        {.exposure = 0.25f, .shoulder = 1, .expected = {137, 99, 71}},
        {.exposure = 2, .expected = {255, 255, 188}},
        {.exposure = 2, .shoulder = 0.5f, .expected = {255, 196, 143}},
        {.exposure = 2, .shoulder = 1, .expected = {240, 177, 129}},
        {.meter = true, .exposure = 0, .expected = {115, 20, 178}},
        {.meter = true, .exposure = 0.0625f, .expected = {20, 76, 245}},
        {.meter = true, .exposure = 0.25f, .expected = {13, 209, 242}},
        {.meter = true, .exposure = 0.5f, .expected = {41, 199, 89}},
        {.meter = true, .exposure = 1, .expected = {250, 227, 54}},
        {.meter = true, .exposure = 4, .expected = {255, 133, 10}},
        {.meter = true, .exposure = 16, .shoulder = 1, .expected = {242, 15, 10}}
    };
    for (size_t i = 0; i < sizeof(patches) / sizeof(patches[0]); i++) {
        gpu_status_t status = gpu_output_patch(game, pass, patches[i]);
        if (status != GPU_OK)
            return status;
    }
    return GPU_OK;
}

static gpu_status_t gpu_output_patch(game_t *game, render_pass_t pass, gpu_output_patch_t patch)
{
    assert(game && !pass.sky);
    assert(pass.scene == &game->scene);
    visual_settings_t visual = {
        .sky = 1, .shoulder = patch.shoulder, .false_color = patch.meter,
        .exposure = patch.meter ? 0.75f : 0.5f, .temperature = 0.5f, .tint = 0.5f,
        .highlights = 0.5f, .shadows = 0.5f, .contrast = 0.5f, .saturation = 0.5f
    };
    pass.visual = &visual;
    pass.env.exposure = patch.exposure;
    pass.env.clear_color = vec_make(1, 0.5f, 0.25f);
    if (patch.meter) {
        /* The meter must ignore bloom, a monochrome grade and a grayscale game stage. */
        pass.env.clear_color = vec_make(0.18f, 0.18f, 0.18f);
        pass.post = &game->post;
        pass.fxaa = true;
        visual.saturation = 0;
        visual.bloom = 1;
        visual.adaptation = 1;
        visual.diffusion = 1;
    }
    gpu_status_t status = gpu_read_pass(&game->renderer, &game->candidate, &pass);
    if (status != GPU_OK)
        return status;
    const uint8_t *pixel = game->candidate.pixels[GPU_OUTPUT_SKY];
    for (size_t i = 0; i < GPU_RGB; i++) {
        if (abs(pixel[i] - patch.expected[i]) > 2)
            return GPU_ERR_PICTURE;
    }
    return game->renderer.stats.bloom_active || game->renderer.meter.valid
               ? GPU_ERR_PICTURE : GPU_OK;
}

static gpu_status_t gpu_output_lens(game_t *game, render_pass_t pass)
{
    assert(game && !pass.sky);
    visual_settings_t visual = {
        .sky = 1, .exposure = 0.5f, .temperature = 0.5f, .tint = 0.5f,
        .highlights = 0.5f, .shadows = 0.5f, .contrast = 0.5f, .saturation = 0.5f
    };
    pass.visual = &visual;
    pass.env = (render_env_t){
        .tone = RENDER_TONE_NONE, .exposure = 1, .light_dir = GPU_OUTPUT_DOWN, .ambient = 1
    };
    gpu_status_t status = gpu_read_pass(&game->renderer, &game->baseline, &pass);
    if (status != GPU_OK)
        return status;
    visual.diffusion = 1;
    status = gpu_read_pass(&game->renderer, &game->candidate, &pass);
    if (status != GPU_OK)
        return status;
    /* The dark side of the ridge should pick up light while distant sky stays black. */
    size_t lifted = 0;
    for (size_t i = 0; i < GPU_PIXELS; ++i) {
        if (game->baseline.pixels[i][0] <= 1 && game->candidate.pixels[i][0] > 5)
            lifted++;
    }
    if (lifted < GPU_OUTPUT_PATCH_PX || game->candidate.pixels[GPU_OUTPUT_SKY][0] > 1)
        return GPU_ERR_PICTURE;
    scene_t *empty = calloc(1, sizeof(*empty));
    if (!empty)
        return GPU_ERR_ALLOC;
    camera_t camera = {0};
    status = gpu_scene_init(empty, &camera, game);
    if (status == GPU_OK) {
        scene_update(empty);
        pass.scene = empty;
        pass.camera = &camera;
        status = gpu_output_adapt(game, pass);
    }
    free(empty);
    return status;
}

static gpu_status_t gpu_output_adapt(game_t *game, render_pass_t pass)
{
    assert(game && pass.visual);
    /* The same 18% reference maps to code 118 at equilibrium. Brightening a
     * scene should briefly overshoot, darkening it should recover more slowly. */
    static const gpu_output_step_t steps[] = {
        {1, 0.09f, 1, 118}, {1.125f, 0.36f, 1, 180}, {1.875f, 0.36f, 1, 122},
        {2, 0.09f, 1, 69}, {2.75f, 0.09f, 1, 98}, {3.5f, 0.09f, 1, 111},
        {3.5f, 0.09f, 0, 85}, {3.55f, 0.36f, 1, 118},
        /* Reverse and gap reset history. These two samples reach opposite EV limits. */
        {3.4f, 0.02f, 1, 80}, {5, 0.9f, 1, 131},
        {0, 0.09f, 0.5f, 100}, {0, 0.36f, 1, 118}
    };
    visual_settings_t visual = *pass.visual;
    pass.visual = &visual;
    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); ++i) {
        float light = steps[i].light;
        pass.env.clear_color = vec_make(light, light, light);
        pass.time_s = steps[i].time_s;
        visual.adaptation = steps[i].strength;
        gpu_status_t status = gpu_read_pass(&game->renderer, &game->candidate, &pass);
        if (status != GPU_OK)
            return status;
        int actual = game->candidate.pixels[GPU_OUTPUT_SKY][0];
        if (abs(actual - steps[i].expected) > 2) {
            fprintf(stderr, "FAIL exposure step %zu got %d expected %d\n",
                    i, actual, steps[i].expected);
            return GPU_ERR_PICTURE;
        }
    }
    printf("PASS lens diffusion and temporal exposure in %s\n",
           game->renderer.scene_target.floating ? "RGBA16F" : "RGBA8");
    return GPU_OK;
}

static gpu_status_t gpu_output_lighting(game_t *game, const gpu_output_fixture_t *fixture,
                                        render_pass_t pass)
{
    assert(game != NULL && fixture != NULL);
    assert(fixture->ground != NN_NONE);
    gpu_status_t status = gpu_output_prepare(game, &pass, fixture, GPU_OUTPUT_BASE);
    if (status != GPU_OK)
        return status;
    pass.sky = &fixture->sky;
    pass.env.tone = RENDER_TONE_NONE;
    pass.env.sun_color = GPU_OUTPUT_ORANGE;
    pass.env.sky_intensity = 1;
    status = gpu_output_capture(game, &pass, fixture->ground);
    if (status != GPU_OK)
        return status;
    uint8_t sky = game->candidate.pixels[GPU_OUTPUT_SKY][0];
    pass.env.sky_intensity = 2;
    status = gpu_output_capture(game, &pass, fixture->ground);
    if (status != GPU_OK)
        return status;
    return gpu_output_check_colors(&game->candidate, sky);
}

static gpu_status_t gpu_output_check_colors(const gpu_frame_t *frame, uint8_t sky)
{
    assert(frame != NULL);
    uint8_t brighter = frame->pixels[GPU_OUTPUT_SKY][0];
    const uint8_t *sun = frame->pixels[GPU_OUTPUT_GROUND];
    bool passed = sky >= 127 && sky <= 129 && brighter >= 174 && brighter <= 177 &&
                  sun[0] == UINT8_MAX && sun[2] == 0;
    printf("%s sky %d -> %d, sun %d %d %d\n",
           passed ? "PASS" : "FAIL", sky, brighter, sun[0], sun[1], sun[2]);
    bool dither = gpu_output_has_dither(frame);
    return passed && dither ? GPU_OK : GPU_ERR_PICTURE;
}

static bool gpu_output_has_dither(const gpu_frame_t *frame)
{
    assert(frame != NULL);
    assert(GPU_OUTPUT_X + GPU_OUTPUT_PATCH_PX <= GPU_WIDTH);
    /* Half intensity encodes to 187.52. Both adjacent codes must appear, no others. */
    uint8_t low = UINT8_MAX;
    uint8_t high = 0;
    for (size_t i = 0; i < GPU_OUTPUT_PATCH_PX; ++i) {
        uint8_t green = frame->pixels[GPU_OUTPUT_GROUND + i][1];
        low = green < low ? green : low;
        high = green > high ? green : high;
    }
    bool passed = low == 187 && high == 188;
    printf("%s flat patch dither %d to %d\n", passed ? "PASS" : "FAIL", low, high);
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
    static const gpu_output_invalid_t invalid[] = {
        {.space = TEXTURE_SRGB, .bytes = sizeof(pixel) - 1,
         .width_px = 1, .height_px = 1, .expected = TEXTURE_ERR_ARG},
        {.space = (texture_space_t)(TEXTURE_SRGB + 1), .bytes = sizeof(pixel),
         .width_px = 1, .height_px = 1, .expected = TEXTURE_ERR_ARG},
        {.space = TEXTURE_SRGB, .bytes = sizeof(pixel),
         .width_px = 0, .height_px = 1, .expected = TEXTURE_ERR_LIMIT},
        {.space = TEXTURE_SRGB, .bytes = sizeof(pixel),
         .width_px = 1, .height_px = -1, .expected = TEXTURE_ERR_LIMIT},
        {.space = TEXTURE_SRGB, .bytes = sizeof(pixel),
         .width_px = INT32_MAX, .height_px = 1, .expected = TEXTURE_ERR_LIMIT}
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        texture_rgba8_t image = {
            .pixels = pixel, .bytes = invalid[i].bytes,
            .width_px = invalid[i].width_px, .height_px = invalid[i].height_px
        };
        texture_t texture = texture_empty();
        texture_status_t status = texture_upload_rgba(&texture, image, invalid[i].space);
        bool rejected = status == invalid[i].expected && !texture_is_live(texture);
        texture_deinit(&texture);
        if (!rejected)
            return GPU_ERR_RENDER;
    }
    bool clean = render_device_is_ok();
    return clean ? GPU_OK : GPU_ERR_RENDER;
}
