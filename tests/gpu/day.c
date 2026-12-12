/* day.c: analytic sky and fog checks in a level camera looking along -Z. */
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
    DAY_NIGHT_MAX = 32
};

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

/* Build the receiver and box from two instances of the fixture's white block. */
static bool day_scene(game_t *game, scene_t *scene, camera_t *camera, float fog);

/* Compare the top and front red channels against the expected linear hemisphere mix. */
static bool day_hemisphere(const gpu_frame_t *frame);

/* Mean display luminance using Rec. 709 weights. */
static double day_mean(const gpu_frame_t *frame);

gpu_status_t gpu_day_capture(game_t *game, gpu_frame_t *out, gpu_day_case_t which)
{
    if (game == NULL || out == NULL)
        return GPU_ERR_ARG;
    bool night = which == GPU_DAY_MIDNIGHT || which == GPU_DAY_NO_SHADOW;
    daylight_t day;
    size_t count = sizeof(DAY_KEYS) / sizeof(DAY_KEYS[0]);
    float hour = night ? 0.0f : 12.0f;
    if (daylight_sample(&day, DAY_KEYS, count, hour, 6, 1.1f) != DAYLIGHT_OK)
        return GPU_ERR_SCENE;
    if (which == GPU_DAY_AMBIENT)
        day.colors.intensity = 0;
    camera_t camera;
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
    float fog = which == GPU_DAY_DRY ? 0 : 0.025f;
    bool ok = day_scene(game, scene, &camera, fog) &&
              render_draw(&game->renderer, &pass) == RENDER_OK &&
              render_read_rgba(out->pixels[0], GPU_WIDTH, GPU_HEIGHT) == RENDER_OK &&
              render_device_ok();
    free(scene);
    return ok ? GPU_OK : GPU_ERR_RENDER;
}

gpu_status_t gpu_check_day(game_t *game)
{
    if (game == NULL)
        return GPU_ERR_ARG;
    gpu_frame_t *a = &game->baseline;
    gpu_frame_t *b = &game->candidate;
    if (gpu_day_capture(game, a, GPU_DAY_NOON) != GPU_OK ||
        gpu_day_capture(game, b, GPU_DAY_DRY) != GPU_OK)
        return GPU_ERR_RENDER;
    size_t sky = DAY_HORIZON_Y * GPU_WIDTH + DAY_HORIZON_X;
    size_t land = sky - GPU_WIDTH;
    bool horizon = false;
    for (size_t i = 0; i < GPU_RGB; i++) {
        int ground = a->pixels[land][i];
        /* The dry control proves the lower pixel belongs to geometry. */
        horizon = horizon || abs(ground - b->pixels[land][i]) > 8;
        if (abs(ground - a->pixels[sky][i]) > 2)
            return GPU_ERR_PICTURE;
    }
    if (gpu_day_capture(game, a, GPU_DAY_MIDNIGHT) != GPU_OK ||
        gpu_day_capture(game, b, GPU_DAY_NO_SHADOW) != GPU_OK)
        return GPU_ERR_RENDER;
    double mean = day_mean(a);
    bool night = mean < (double)DAY_NIGHT_MAX && memcmp(a, b, sizeof(*a)) == 0;
    if (gpu_day_capture(game, a, GPU_DAY_AMBIENT) != GPU_OK)
        return GPU_ERR_RENDER;
    bool hemisphere = day_hemisphere(a);
    printf("%s noon horizon, %s midnight (mean %.2f), %s hemisphere\n",
           horizon ? "PASS" : "FAIL", night ? "PASS" : "FAIL", mean,
           hemisphere ? "PASS" : "FAIL");
    return horizon && night && hemisphere ? GPU_OK : GPU_ERR_PICTURE;
}

static bool day_scene(game_t *game, scene_t *scene, camera_t *camera, float fog)
{
    size_t eye, land, box;
    scene_material_t earth = {.tint = {0.1f, 0.06f, 0.02f}, .fog_per_m = fog};
    scene_material_t white = {.tint = {1, 1, 1}};
    if (scene_init(scene) != SCENE_OK || camera_init(camera, DAY_CAMERA) != CAMERA_OK ||
        scene_add(scene, &eye, NN_NONE) != SCENE_OK ||
        scene_capture_ref(scene, &camera->node, eye) != SCENE_OK ||
        scene_set_position(scene, eye, vec_make(0, 3, 0)) != SCENE_OK ||
        scene_add(scene, &land, NN_NONE) != SCENE_OK ||
        scene_set_drawable(scene, land, game->block, game->white) != SCENE_OK ||
        scene_set_material(scene, land, earth) != SCENE_OK ||
        scene_set_position(scene, land, vec_make(0, -2, -400)) != SCENE_OK ||
        scene_set_scale(scene, land, vec_make(1800, 1, 800)) != SCENE_OK ||
        scene_add(scene, &box, NN_NONE) != SCENE_OK ||
        scene_set_drawable(scene, box, game->block, game->white) != SCENE_OK ||
        scene_set_material(scene, box, white) != SCENE_OK ||
        scene_set_position(scene, box, vec_make(0, 0, -5)) != SCENE_OK)
        return false;
    scene_update(scene);
    return true;
}

static bool day_hemisphere(const gpu_frame_t *frame)
{
    int top = frame->pixels[DAY_TOP_Y * GPU_WIDTH + DAY_BOX_X][0];
    int side = frame->pixels[DAY_SIDE_Y * GPU_WIDTH + DAY_BOX_X][0];
    float expected_top = DAY_KEYS[1].colors.zenith.x;
    float expected_side = (expected_top + DAY_KEYS[1].colors.ground.x) * 0.5f;
    printf("Hemisphere top %d side %d\n", top, side);
    return top > side && fabsf((float)top - 255 * color_linear_to_srgb(expected_top)) <= 2 &&
           fabsf((float)side - 255 * color_linear_to_srgb(expected_side)) <= 2;
}

static double day_mean(const gpu_frame_t *frame)
{
    double sum = 0;
    for (size_t i = 0; i < GPU_PIXELS; i++) {
        const uint8_t *p = frame->pixels[i];
        sum += 0.2126 * p[0] + 0.7152 * p[1] + 0.0722 * p[2];
    }
    return sum / (double)GPU_PIXELS;
}
