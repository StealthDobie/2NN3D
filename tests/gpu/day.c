/* day.c: analytic sky and fog checks in a level camera looking along -Z. */
#include <float.h>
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

/* Create a level camera at the supplied world height. */
static bool day_camera(scene_t *scene, camera_t *camera, float height);

typedef struct {
    scene_material_t material;
    vec3_t position;
    vec3_t scale;
} day_block_t;

/* Place one textured block in the test scene. */
static bool day_block(game_t *game, scene_t *scene, day_block_t block);

/* Submit the pass and read its actual dimensions. */
static bool day_read(game_t *game, gpu_frame_t *frame, const render_pass_t *pass);

/* Require finite scaled radiance before any draw. Use a separate pass for invalid input. */
static bool day_rejects_overflow(game_t *game, const render_pass_t *pass);

/* Build the receiver and box from two instances of the fixture's white block. */
static bool day_scene(game_t *game, scene_t *scene, camera_t *camera, float fog);

/* Compare the top and front red channels against the expected linear hemisphere mix. */
static bool day_hemisphere(const gpu_frame_t *frame);

/* Mean display luminance using Rec. 709 weights. */
static double day_mean(const gpu_frame_t *frame);

/* Check optical depth at the centre of a black wall one metre from a level camera. */
static bool day_low_fog(game_t *game, gpu_frame_t *frame);

gpu_status_t gpu_day_capture(game_t *game, gpu_frame_t *out, gpu_day_case_t which)
{
    if (game == NULL || out == NULL)
        return GPU_ERR_ARG;
    bool night = which == GPU_DAY_MIDNIGHT || which == GPU_DAY_NO_SHADOW;
    daylight_t day = {0};
    const daylight_cfg_t cfg = {
        .keys = DAY_KEYS, .count = sizeof(DAY_KEYS) / sizeof(DAY_KEYS[0]),
        .sunrise_hour = 6, .tilt_rad = 1.1f
    };
    float hour = night ? 0.0f : 12.0f;
    if (daylight_sample(&cfg, &day, hour) != DAYLIGHT_OK)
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
    float fog = which == GPU_DAY_DRY ? 0 : 0.025f;
    bool ok = day_scene(game, scene, &camera, fog);
    if (ok && which == GPU_DAY_NOON)
        ok = day_rejects_overflow(game, &pass);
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
    if (gpu_day_capture(game, a, GPU_DAY_NOON) != GPU_OK)
        return GPU_ERR_RENDER;
    if (gpu_day_capture(game, b, GPU_DAY_DRY) != GPU_OK)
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
    if (gpu_day_capture(game, a, GPU_DAY_MIDNIGHT) != GPU_OK)
        return GPU_ERR_RENDER;
    if (gpu_day_capture(game, b, GPU_DAY_NO_SHADOW) != GPU_OK)
        return GPU_ERR_RENDER;
    double mean = day_mean(a);
    bool night = mean < (double)DAY_NIGHT_MAX && memcmp(a, b, sizeof(*a)) == 0;
    if (gpu_day_capture(game, a, GPU_DAY_AMBIENT) != GPU_OK)
        return GPU_ERR_RENDER;
    bool hemisphere = day_hemisphere(a);
    bool fog = day_low_fog(game, a);
    printf("%s noon horizon, %s midnight (mean %.2f), %s hemisphere\n",
           horizon ? "PASS" : "FAIL", night ? "PASS" : "FAIL", mean,
           hemisphere ? "PASS" : "FAIL");
    return horizon && night && hemisphere && fog ? GPU_OK : GPU_ERR_PICTURE;
}

static bool day_low_fog(game_t *game, gpu_frame_t *frame)
{
    /* Odd dimensions put the centre ray exactly on the horizontal. White
     * horizon fog over black geometry isolates opacity in the red channel. */
    enum { WIDTH = GPU_WIDTH - 1, HEIGHT = GPU_HEIGHT - 1 };
    const float y = -85, density = 1e-37f;
    daylight_t day = {.colors = {.horizon = {1, 1, 1}, .falloff_per_m = 1},
                      .direction = {0, 1, 0}};
    scene_t *scene = calloc(1, sizeof(*scene));
    if (scene == NULL)
        return false;
    camera_t camera = {0};
    scene_material_t material = {.fog_per_m = density};
    render_pass_t pass = {
        .scene = scene, .camera = &camera, .daylight = &day,
        .width_px = WIDTH, .height_px = HEIGHT,
        .env = {.tone = RENDER_TONE_NONE, .exposure = 1, .sky_intensity = 1}
    };
    bool ok = day_camera(scene, &camera, y);
    day_block_t wall = {material, vec_make(0, y - 1, -1.5f), {1, 1, 1}};
    if (ok)
        ok = day_block(game, scene, wall);
    if (ok) {
        scene_update(scene);
        ok = day_read(game, frame, &pass);
    }
    free(scene);
    if (!ok)
        return false;
    float fog = daylight_fog(density, 1, (daylight_ray_t){1, y, y});
    float expected = 255 * color_linear_to_srgb(fog);
    int pixel = frame->pixels[HEIGHT / 2 * WIDTH + WIDTH / 2][0];
    printf("Low altitude fog %d expected %.2f\n", pixel, expected);
    return fabsf((float)pixel - expected) <= 2;
}

static bool day_scene(game_t *game, scene_t *scene, camera_t *camera, float fog)
{
    scene_material_t earth = {.tint = {0.1f, 0.06f, 0.02f}, .fog_per_m = fog};
    scene_material_t white = {.tint = {1, 1, 1}};
    if (!day_camera(scene, camera, 3))
        return false;
    day_block_t land = {earth, {0, -2, -400}, {1800, 1, 800}};
    day_block_t box = {white, {0, 0, -5}, {1, 1, 1}};
    if (!day_block(game, scene, land))
        return false;
    if (!day_block(game, scene, box))
        return false;
    scene_update(scene);
    return true;
}

static bool day_camera(scene_t *scene, camera_t *camera, float height)
{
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

static bool day_block(game_t *game, scene_t *scene, day_block_t block)
{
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
    if (render_draw(&game->renderer, pass) != RENDER_OK)
        return false;
    if (render_read_rgba(frame->pixels[0], pass->width_px, pass->height_px) != RENDER_OK)
        return false;
    return render_device_is_ok();
}

static bool day_rejects_overflow(game_t *game, const render_pass_t *pass)
{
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
