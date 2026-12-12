/* day.c: analytic sky and fog checks in a level camera looking along -Z. */

#include <assert.h>
#include <float.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gpu.h"
#include "nn3d/color.h"

enum {
    DAY_HORIZON_X = 216,
    DAY_HORIZON_Y = GPU_HEIGHT / 2,
    DAY_BOX_X = GPU_WIDTH / 2,
    DAY_TOP_Y = 72,
    DAY_SIDE_Y = 61,
    DAY_NIGHT_MAX = 32,
    DAY_TOLERANCE = 2,
    DAY_DRY_DELTA = 8,
    DAY_WALL_WIDTH = GPU_WIDTH - 1,
    DAY_WALL_HEIGHT = GPU_HEIGHT - 1
};

static const float DAY_FOG_PER_M = 0.025f;
static const float DAY_WALL_Y_M = -85;
static const float DAY_WALL_FOG_PER_M = 1e-37f;
static const float DAY_EYE_HEIGHT_M = 3;

static const camera_cfg_t DAY_CAMERA = {
    .lens = {.fov_y_rad = 1.570796327f, .near_m = 0.1f, .far_m = 1000},
    .chase = {.min_length_m = 1, .terrain_samples = 1}
};
static const daylight_key_t DAY_KEYS[] = {
    {.hour = 0, .colors = {.zenith = {0.002f, 0.003f, 0.006f},
                           .horizon = {0.004f, 0.006f, 0.012f},
                           .ground = {0.001f, 0.001f, 0.001f}, .sun = {1, 1, 1},
                           .intensity = 1, .falloff_per_m = 0.1f}},
    {.hour = 12, .colors = {.zenith = {0.25f, 0.4f, 0.8f}, .horizon = {0.6f, 0.7f, 0.8f},
                            .ground = {0.05f, 0.04f, 0.03f}, .sun = {1, 0.85f, 0.7f},
                            .intensity = 1.25f, .falloff_per_m = 0.1f}}
};

static const daylight_cfg_t DAY_CYCLE = {
    .keys = DAY_KEYS, .count = sizeof(DAY_KEYS) / sizeof(DAY_KEYS[0]),
    .sunrise_hour = 6, .tilt_rad = 1.1f
};

typedef struct {
    scene_material_t material;
    vec3_t position;
    vec3_t scale;
} day_block_t;

/* Create a level camera at the supplied world height. */
static bool day_camera(scene_t *scene, camera_t *camera, float height);

/* Place one textured block in the test scene. */
static bool day_block(const game_t *game, scene_t *scene, day_block_t block);

/* Submit the pass and read its actual dimensions. */
static bool day_read(game_t *game, gpu_frame_t *frame, const render_pass_t *pass);

/* Require finite scaled radiance before any draw. Use a separate pass for invalid input. */
static bool day_is_overflow_rejected(game_t *game, const render_pass_t *pass);

/* Build the receiver and box from two instances of the fixture's white block. */
static bool day_scene(const game_t *game, scene_t *scene, camera_t *camera, float fog);

/* Confirm the fogged terrain approaches the sky at the same screen column. */
static bool day_is_horizon_matched(const gpu_frame_t *noon, const gpu_frame_t *dry);

/* Compare the top and front red channels against the expected linear hemisphere mix. */
static bool day_is_hemisphere_lit(const gpu_frame_t *frame);

/* Mean display luminance using Rec. 709 weights. */
static double day_mean(const gpu_frame_t *frame);

/* Check optical depth at the centre of a black wall one metre from a level camera. */
static bool day_low_fog(game_t *game, gpu_frame_t *frame);

gpu_status_t gpu_day_capture(game_t *game, gpu_frame_t *out, gpu_day_case_t which)
{
    if (game == NULL || out == NULL || (size_t)which > GPU_DAY_AMBIENT)
        return GPU_ERR_ARG;
    bool night = which == GPU_DAY_MIDNIGHT || which == GPU_DAY_NO_SHADOW;
    daylight_t day = {0};
    float hour = night ? DAY_KEYS[0].hour : DAY_KEYS[1].hour;
    daylight_status_t sampled = daylight_sample(&DAY_CYCLE, &day, hour);
    if (sampled != DAYLIGHT_OK)
        return GPU_ERR_SCENE;
    if (which == GPU_DAY_AMBIENT)
        day.colors.intensity = 0;
    camera_t camera = {0};
    scene_t *scene = calloc(1, sizeof(*scene));
    if (scene == NULL)
        return GPU_ERR_ALLOC;
    render_pass_t pass = {
        .scene = scene, .camera = &camera, .daylight = &day,
        .width_px = GPU_WIDTH, .height_px = GPU_HEIGHT,
        .env = {.tone = RENDER_TONE_NONE, .exposure = 1, .sky_intensity = 1,
                .shadow = {.radius_m = 20, .bias = 0.00005f, .strength = 0.8f}}
    };
    if (which == GPU_DAY_NO_SHADOW)
        pass.env.shadow.strength = 0;
    float fog = which == GPU_DAY_DRY ? 0 : DAY_FOG_PER_M;
    bool ok = day_scene(game, scene, &camera, fog);
    if (ok && which == GPU_DAY_NOON)
        ok = day_is_overflow_rejected(game, &pass);
    if (ok)
        ok = day_read(game, out, &pass);
    free(scene);
    return ok ? GPU_OK : GPU_ERR_RENDER;
}

gpu_status_t gpu_check_day(game_t *game)
{
    if (game == NULL)
        return GPU_ERR_ARG;
    gpu_frame_t *a = &game->baseline;
    gpu_frame_t *b = &game->candidate;
    gpu_status_t status = gpu_day_capture(game, a, GPU_DAY_NOON);
    if (status != GPU_OK)
        return status;
    uint64_t noon_draws = game->renderer.stats.draw_calls;
    status = gpu_day_capture(game, b, GPU_DAY_DRY);
    if (status != GPU_OK)
        return status;
    bool horizon = day_is_horizon_matched(a, b);
    status = gpu_day_capture(game, a, GPU_DAY_MIDNIGHT);
    if (status != GPU_OK)
        return status;
    uint64_t night_draws = game->renderer.stats.draw_calls;
    status = gpu_day_capture(game, b, GPU_DAY_NO_SHADOW);
    if (status != GPU_OK)
        return status;
    /* A black sun can hide an unnecessary depth pass. Check the work as well as the pixels. */
    bool bypass = night_draws < noon_draws && night_draws == game->renderer.stats.draw_calls;
    double mean = day_mean(a);
    bool night = bypass && mean < (double)DAY_NIGHT_MAX && memcmp(a, b, sizeof(*a)) == 0;
    status = gpu_day_capture(game, a, GPU_DAY_AMBIENT);
    if (status != GPU_OK)
        return status;
    bool hemisphere = day_is_hemisphere_lit(a);
    bool fog = day_low_fog(game, a);
    printf("Daylight draws at noon %" PRIu64 ", midnight %" PRIu64 "\n", noon_draws, night_draws);
    printf("%s noon horizon, %s midnight (mean %.2f), %s hemisphere\n",
           horizon ? "PASS" : "FAIL", night ? "PASS" : "FAIL", mean,
           hemisphere ? "PASS" : "FAIL");
    return horizon && night && hemisphere && fog ? GPU_OK : GPU_ERR_PICTURE;
}

static bool day_is_horizon_matched(const gpu_frame_t *noon, const gpu_frame_t *dry)
{
    assert(noon && dry);
    size_t sky = DAY_HORIZON_Y * GPU_WIDTH + DAY_HORIZON_X;
    size_t land = sky - GPU_WIDTH;
    bool terrain = false;
    for (size_t i = 0; i < GPU_RGB; i++) {
        int ground = noon->pixels[land][i];
        /* The dry control proves the lower pixel belongs to geometry. */
        terrain = terrain || abs(ground - dry->pixels[land][i]) > DAY_DRY_DELTA;
        if (abs(ground - noon->pixels[sky][i]) > DAY_TOLERANCE)
            return false;
    }
    return terrain;
}

static bool day_low_fog(game_t *game, gpu_frame_t *frame)
{
    assert(game && frame);
    /* Odd dimensions put the centre ray exactly on the horizontal. White
     * horizon fog over black geometry isolates opacity in the red channel. */
    daylight_t day = {.colors = {.horizon = {1, 1, 1}, .falloff_per_m = 1},
                      .direction = {0, 1, 0}};
    scene_t *scene = calloc(1, sizeof(*scene));
    if (scene == NULL)
        return false;
    camera_t camera = {0};
    render_pass_t pass = {
        .scene = scene, .camera = &camera, .daylight = &day,
        .width_px = DAY_WALL_WIDTH, .height_px = DAY_WALL_HEIGHT,
        .env = {.tone = RENDER_TONE_NONE, .exposure = 1, .sky_intensity = 1}
    };
    bool ok = day_camera(scene, &camera, DAY_WALL_Y_M);
    day_block_t wall = {.material = {.fog_per_m = DAY_WALL_FOG_PER_M},
                        .position = {0, DAY_WALL_Y_M - 1, -1.5f}, .scale = {1, 1, 1}};
    if (ok)
        ok = day_block(game, scene, wall);
    if (ok) {
        scene_update(scene);
        ok = day_read(game, frame, &pass);
    }
    free(scene);
    if (!ok)
        return false;
    daylight_ray_t ray = {.depth_m = 1, .start_y_m = DAY_WALL_Y_M, .end_y_m = DAY_WALL_Y_M};
    float fog = daylight_fog(DAY_WALL_FOG_PER_M, day.colors.falloff_per_m, ray);
    float expected = UINT8_MAX * color_linear_to_srgb(fog);
    size_t centre = DAY_WALL_HEIGHT / 2 * DAY_WALL_WIDTH + DAY_WALL_WIDTH / 2;
    int pixel = frame->pixels[centre][0];
    printf("Low altitude fog %d expected %.2f\n", pixel, expected);
    return fabsf((float)pixel - expected) <= (float)DAY_TOLERANCE;
}

static bool day_scene(const game_t *game, scene_t *scene, camera_t *camera, float fog)
{
    assert(game && scene && camera);
    scene_material_t earth = {.tint = {0.1f, 0.06f, 0.02f}, .fog_per_m = fog};
    scene_material_t white = {.tint = {1, 1, 1}};
    bool ready = day_camera(scene, camera, DAY_EYE_HEIGHT_M);
    if (!ready)
        return false;
    /* Keep the front edge off the camera plane. A vertex with clip W = 0
     * can corrupt depth interpolation on software WebGL implementations. */
    day_block_t land = {.material = earth, .position = {0, -2, -400.5f}, .scale = {1800, 1, 799}};
    ready = day_block(game, scene, land);
    if (!ready)
        return false;
    day_block_t box = {.material = white, .position = {0, 0, -5}, .scale = {1, 1, 1}};
    ready = day_block(game, scene, box);
    if (!ready)
        return false;
    scene_update(scene);
    return true;
}

static bool day_camera(scene_t *scene, camera_t *camera, float height)
{
    assert(scene && camera);
    size_t eye = NN_NONE;
    if (scene_init(scene) != SCENE_OK)
        return false;
    if (camera_init(camera, DAY_CAMERA) != CAMERA_OK)
        return false;
    if (scene_add(scene, &eye, NN_NONE) != SCENE_OK)
        return false;
    if (scene_capture_ref(scene, &camera->node, eye) != SCENE_OK)
        return false;
    return scene_set_position(scene, eye, vec_make(0, height, 0)) == SCENE_OK;
}

static bool day_block(const game_t *game, scene_t *scene, day_block_t block)
{
    assert(game && scene);
    size_t node = NN_NONE;
    if (scene_add(scene, &node, NN_NONE) != SCENE_OK)
        return false;
    if (scene_set_drawable(scene, node, game->block_mesh, game->white) != SCENE_OK)
        return false;
    if (scene_set_material(scene, node, block.material) != SCENE_OK)
        return false;
    if (scene_set_position(scene, node, block.position) != SCENE_OK)
        return false;
    return scene_set_scale(scene, node, block.scale) == SCENE_OK;
}

static bool day_read(game_t *game, gpu_frame_t *frame, const render_pass_t *pass)
{
    assert(game && frame && pass);
    if (render_draw(&game->renderer, pass) != RENDER_OK)
        return false;
    if (render_read_rgba(frame->pixels[0], pass->width_px, pass->height_px) != RENDER_OK)
        return false;
    return render_device_is_ok();
}

static bool day_is_overflow_rejected(game_t *game, const render_pass_t *pass)
{
    assert(game && pass && pass->daylight);
    daylight_t day = *pass->daylight;
    render_pass_t invalid = *pass;
    invalid.daylight = &day;
    renderer_t *renderer = &game->renderer;
    day.direction = vec_make(0, 1, 0);
    day.colors.intensity = FLT_MAX;
    day.colors.sun.y = 2;
    if (render_draw(renderer, &invalid) != RENDER_ERR_ARG)
        return false;
    day = *pass->daylight;
    invalid.env.sky_intensity = FLT_MAX;
    day.colors.zenith.x = 2;
    if (render_draw(renderer, &invalid) != RENDER_ERR_ARG)
        return false;
    day = *pass->daylight;
    day.colors.horizon.y = 2;
    if (render_draw(renderer, &invalid) != RENDER_ERR_ARG)
        return false;
    day = *pass->daylight;
    day.colors.ground.z = 2;
    if (render_draw(renderer, &invalid) != RENDER_ERR_ARG)
        return false;
    return render_device_is_ok();
}

static bool day_is_hemisphere_lit(const gpu_frame_t *frame)
{
    assert(frame);
    int top = frame->pixels[DAY_TOP_Y * GPU_WIDTH + DAY_BOX_X][0];
    int side = frame->pixels[DAY_SIDE_Y * GPU_WIDTH + DAY_BOX_X][0];
    float expected_top = DAY_KEYS[1].colors.zenith.x;
    float expected_side = (expected_top + DAY_KEYS[1].colors.ground.x) * 0.5f;
    printf("Hemisphere top %d side %d\n", top, side);
    float top_delta = fabsf((float)top - UINT8_MAX * color_linear_to_srgb(expected_top));
    float side_delta = fabsf((float)side - UINT8_MAX * color_linear_to_srgb(expected_side));
    return top > side && top_delta <= (float)DAY_TOLERANCE && side_delta <= (float)DAY_TOLERANCE;
}

static double day_mean(const gpu_frame_t *frame)
{
    assert(frame);
    double sum = 0;
    for (size_t i = 0; i < GPU_PIXELS; i++) {
        const uint8_t *p = frame->pixels[i];
        sum += 0.2126 * p[0] + 0.7152 * p[1] + 0.0722 * p[2];
    }
    return sum / (double)GPU_PIXELS;
}
